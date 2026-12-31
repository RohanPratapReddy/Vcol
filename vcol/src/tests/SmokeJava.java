import java.nio.file.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.stream.*;
import vcol.*;

/** The Java package from outside: tables, databases, an archive, versions, tasks. Run: java -cp CLASSES -Dvcol.library=LIBRARY SmokeJava.java */
public final class SmokeJava {
    static Path dir;
    static String at(String... p) { return dir.resolve(Path.of("", p)).toString(); }
    static void must(boolean yes, String what) { if (!yes) throw new AssertionError(what); }
    static void refused(String what, Callable<?> f) throws Exception { try { f.call(); } catch (VcolException e) { return; } throw new AssertionError(what + " was not refused"); }
    static List<Long> ids(Table t) { try (t) { return Arrays.stream((long[]) t.read("id").get("id").values()).boxed().toList(); } }
    static void put(String path, Writer.Mode mode, long... ids) { try (Writer w = Writer.open(path, mode, null)) { w.write(Column.of("id", ids)); w.finish(); } }

    static void table() throws Exception {
        String p = at("t.vcol");
        try (Writer w = Writer.open(p)) {
            w.write(Column.of("id", 1L, 2L, 3L), Column.text("name", "one", null, "three"));
            must(w.finish().rows() == 3, "rows written");
        }
        try (Table t = Table.open(p)) {
            must(t.rows() == 3 && t.names().equals(List.of("id", "name")), "rows and names");
            must(t.find("id", 2L).length == 1, "find");
            t.verify();
        }
        must(ids(Table.open(p)).equals(List.of(1L, 2L, 3L)), "values");
        refused("a missing file", () -> Table.open(at("missing.vcol")));
        Files.writeString(Path.of(at("bad.vcol")), "no table");
        refused("a bad file", () -> Table.openSafe(at("bad.vcol"), new Table.SafeOptions()));
    }

    static void database() throws Exception {
        try (Database d = Database.open(at("d.vcol"), new Database.Options().create())) {
            d.exec("CREATE TABLE a (id int PRIMARY KEY, t text)");
            d.exec("INSERT INTO a VALUES (1, 'x'), (2, 'y')");
            must(d.exec("SELECT id, t FROM a WHERE id = 2").rows().size() == 1, "one row");
            refused("a missing table", () -> d.exec("SELECT nothing FROM nowhere"));
            must(d.checkProgram("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END").contains("\"ok\":true") && d.checkProgram("CREATE FUNCTION f() BEGIN").contains("\"ok\":false"), "a program is checked");
            must(d.lookAtProgram("SELECT x FROM nowhere").contains("\"name\":\"nowhere\""), "a table that is not there"); must(d.setProgram("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END", "{\"name\":\"g\"}").contains("FUNCTION g()"), "another name");
            d.texts("{\"do\":\"save\",\"text\":\"KEY set written 1; KEY get written\"}"); must(d.texts("{\"do\":\"run\"}").contains("\"ok\":true,\"done\":2"), "a text runs"); d.texts("{\"do\":\"drop\"}");
            must(d.sheet("{\"do\":\"list\"}").contains("\"sheets\":[]"), "no sheets"); must(d.programChanges().contains("\"objects\":[]") && d.programUses("table", "t").contains("\"uses\":[]"), "no changes, no uses"); refused("a change of nothing", () -> { d.alterProgram("{}", -1); return null; }); refused("rights for nobody", () -> { d.changeRights("GRANT select ON * TO nobody", -1); return null; }); refused("an import of nothing", () -> { d.importPrograms("SELECT 1", -1); return null; });
            d.beginTrial(); must(d.endTrial().equals("{\"not_done\":[]}"), "a test run"); must(d.step("{\"do\":\"start\",\"text\":\"SELECT 7\",\"ms\":5000}").contains("\"rows\":[[7]]"), "a run");
            must(d.programs(true).contains("\"objects\":[]"), "no programs"); refused("a wrong hash", () -> { d.approvePrograms("00"); return null; }); refused("no such program", () -> { d.dropProgram("function", "f"); return null; }); refused("no such user", () -> { d.login("a", "b"); return null; }); d.logout();
            d.doc("{\"insert\":\"o\",\"documents\":[{\"_id\":1,\"a\":\"x\"}]}");
            must(d.doc("{\"find\":\"o\"}").contains("\"a\""), "a document");
            try (Keys k = d.keys(Keys.Sync.EACH, 0); KeySession c = k.connect()) {
                c.run("SET", "k", "v");
                must("v".equals(String.valueOf(c.run("GET", "k"))), "a key");
            }
        }
    }

    static void archive() throws Exception {
        Files.createDirectories(Path.of(at("in", "sub")));
        Files.writeString(Path.of(at("in", "a.txt")), "first line\nneedle here\n");
        byte[] sevens = new byte[100000];
        Arrays.fill(sevens, (byte) 7);
        Files.write(Path.of(at("in", "sub", "b.bin")), sevens);
        String p = at("a.vcola");
        must(((Number) Archive.pack(at("in"), p, null).get("files")).longValue() == 2, "packed files");
        must(Archive.isArchive(p) && !Archive.isArchive(at("t.vcol")), "isArchive");
        try (Archive a = Archive.open(p, true, null)) {
            must(new String(a.read("a.txt")).equals("first line\nneedle here\n"), "read");
            must(Arrays.equals(a.read("sub/b.bin", 99998, 10), new byte[] {7, 7}), "a part");
            must(((Number) a.grep("needle", null).get(0).get("line")).longValue() == 2, "grep");
            must(a.find("**/*.bin").size() == 1, "find");
            a.put("new.txt", "new".getBytes(), null);
            try { a.change(() -> { a.put("never.txt", new byte[1], null); throw new IllegalStateException("stop"); }); must(false, "change went on"); } catch (IllegalStateException e) { }
            refused("a file that was rolled back", () -> a.stat("never.txt"));
            a.move("new.txt", "sub/moved.txt");
            a.remove("a.txt");
            must(((List<?>) a.test().get("notes")).isEmpty(), "test");
            a.unpack(at("out"), null);
        }
        must(Files.readString(Path.of(at("out", "sub", "moved.txt"))).equals("new") && !Files.exists(Path.of(at("out", "a.txt"))), "unpacked");
    }

    static void versions() throws Exception {
        String p = at("v.vcol");
        put(p, Writer.Mode.NEW, 1, 2, 3);
        must(!Versions.exist(p), "no versions yet");
        Versions v = Versions.init(p, Map.of("author", "smoke"));
        must(Versions.exist(p), "versions");
        v.branch("dev", null);
        put(v.work("dev"), Writer.Mode.APPEND, 4);
        must(Boolean.TRUE.equals(v.commit("a row more", Map.of("branch", "dev")).get("changed")), "commit");
        must(ids(Table.open(p + "@dev")).equals(List.of(1L, 2L, 3L, 4L)) && ids(Table.open(p)).equals(List.of(1L, 2L, 3L)), "the branch alone has the row");
        must(Boolean.FALSE.equals(v.diff("main", "dev", null).get("same")), "diff");
        must(Boolean.FALSE.equals(v.merge("dev", "main", null).get("waits")), "merge");
        must(ids(Table.open(p + "@main")).size() == 4, "merged");
        must(((Number) v.verify("dev").get("bad")).longValue() == 0 && v.branches().size() == 2, "verify and branches");
        refused("an unknown version", () -> v.show("no-such-name"));
    }

    static void tasks() throws Exception {
        Object r = Workers.start("sql", Map.of("path", at("d.vcol"), "sql", "SELECT count(*) AS n FROM a")).get(20, TimeUnit.SECONDS);
        must(String.valueOf(r).contains("2"), "the task sql");
        must(Workers.submit(() -> 42, null).get(20, TimeUnit.SECONDS) == 42, "a task of our own");
        Workers.excel("export", Map.of("path", at("d.vcol"), "to", at("book.xlsx")));
        must(((List<?>) Workers.excel("sheets", Map.of("from", at("book.xlsx")))).size() >= 1, "the sheets of a workbook");
        Vcol.write(Vcol.tableAddress(at("many.vcol"), "main", "a"), Column.of("id", 1L, 2L));
        Workers.tables("add", at("many.vcol"), Map.of("table", "A", "rows", List.of(Map.of("id", 3))));
        must(String.valueOf(Workers.tables("list", at("many.vcol"), Map.of())).equals("{tables=[{name=a, id=0, rows=2}, {name=A, id=1, rows=1}], named=true}"), "several tables in a file");
        must(String.valueOf(Workers.dataset("save", at("many.vcol"), Map.of("revision", 0, "objects", List.of(Map.of("number", 0, "kind", "input", "name", "rate", "text", Map.of("value", 2)))))).contains("numbers=[1]"), "an input");
        must(String.valueOf(Workers.dataset("get", at("many.vcol"), Map.of("number", 1))).contains("value=2"), "its value");
        must(String.valueOf(Workers.history("on", at("many.vcol"), Map.of("most", 300))).contains("index_bytes=2"), "a history");
        must(String.valueOf(Workers.history("list", at("many.vcol"), Map.of())).contains("switched on"), "its list");
        must(String.valueOf(Workers.history("off", at("many.vcol"), Map.of())).contains("on=false, exists=true"), "switched off");
        must(String.valueOf(Workers.config("check", at("many.vcol"), Map.of())).contains("wrong=0"), "what belongs to the data");
        must(String.valueOf(Workers.identity("show", at("many.vcol"))).contains("kind=data") && String.valueOf(Workers.filelog("state", at("many.vcol"), Map.of())).contains("on=false") && String.valueOf(Workers.descriptions("list", at("many.vcol"), Map.of())).contains("of=versions"), "which file, its log, its descriptions");
        Workers.pack("pack", Map.of("what", List.of(at("many.vcol")), "to", at("many.pkg.vcol")));
        must(String.valueOf(Workers.pack("check", Map.of("path", at("many.pkg.vcol")))).contains("wrong=0"), "a package");
        must(String.valueOf(Workers.autosave("set", Map.of("path", at("many.vcol"), "after_ms", 4000))).contains("after_ms=4000") && String.valueOf(Workers.autosave("reset", Map.of("path", at("many.vcol")))).contains("own=false"), "when changes are saved");
        must(String.valueOf(Workers.nested("info", Map.of("path", at("many.pkg.vcol")))).contains("use=package"), "a file with files in it");
        vcol.FileSystem.make(at("disk.vcol"), null);
        try (vcol.FileSystem f = vcol.FileSystem.open(at("disk.vcol"))) {
            f.folder("/notes", null); f.keepVersions(5, 0); f.put("/notes/a.txt", "hello".getBytes()); f.put("/notes/a.txt", "hello again".getBytes()); f.put("/notes/none", new byte[0]); f.write("/notes/a.txt", 0, "H".getBytes());
            must(new String(f.read("/notes/a.txt")).equals("Hello again") && f.read("/notes/none").length == 0 && f.list("/notes", null).size() == 2 && !f.versions("/notes/a.txt").isEmpty(), "a file system");
            must(String.valueOf(f.git("state", null)).contains("Git"), "git");
            must(String.valueOf(f.code("tools", null)).contains("clang++"), "code");
            try { f.git("log", Map.of("folder", "/notes")); must(false, "a history where there is none"); } catch (VcolException e) { }
        }
        Object view = ((Map<?, ?>) Workers.view("open", Map.of("path", at("disk.vcol"), "place", "notes/a.txt", "kind", "text"))).get("view");
        Workers.view("ask", Map.of("view", view, "ask", Map.of("do", "find", "find", "again"))); Workers.view("close", Map.of("view", view));
        must(String.valueOf(Workers.search("find", Map.of("pattern", "b+", "on", "a\nabbbc\n"))).contains("line=2"), "a pattern in a text");
        must(String.valueOf(Workers.folder("name", Map.of("values", Map.of("day", "2026-12-30")))).contains("day=2026-12-30") && String.valueOf(Workers.users("place", Map.of())).contains("exists"), "folder, users");
        must(String.valueOf(Workers.tidy(Map.of("path", ".", "rules", java.util.List.of(Map.of("files", "nothing", "days", 1))))).contains("files"), "tidy");
        try { Workers.far("close", Map.of("far", 99)); must(false, "far"); } catch (RuntimeException e) { must(String.valueOf(e).contains("no far") || String.valueOf(e.getCause()).contains("no far"), "far says why"); }
        must(String.valueOf(Workers.office("state", Map.of())).contains("LibreOffice") && String.valueOf(Workers.ffmpeg("state", Map.of())).contains("FFmpeg"), "programs of the user");
        Workers.partitions("write", at("s.ptn.lku"), Map.of("table", "t", "rows", List.of(Map.of("id", 1), Map.of("id", 2), Map.of("id", 3)), "split", Map.of("rows", 2)));
        must(String.valueOf(((Map<?, ?>) Workers.partitions("read", at("s.ptn.lku"), Map.of("table", "t", "ids", List.of(2, 0)))).get("data")).equals("[{id=3}, {id=1}]"), "a table in many files");
        must(((List<?>) ((Map<?, ?>) Workers.blocks(null, Map.of("do", "catalog"))).get("functions")).size() > 600, "the functions of blocks");
        must(String.valueOf(((Map<?, ?>) Workers.blocks(at("d.vcol"), Map.of("table", "a", "steps", List.of(Map.of("do", "group", "values", List.of(Map.of("do", "count"))))))).get("rows")).equals("[[2]]"), "blocks");
        try { Workers.start("no such task", Map.of()).get(20, TimeUnit.SECONDS); must(false, "an unknown task ran"); } catch (ExecutionException | VcolException e) { }
        must(Workers.drain(5000) == 0, "drain");
    }

    public static void main(String[] a) throws Exception {
        dir = Files.createTempDirectory("vcol-java-");
        table(); database(); archive(); versions(); tasks();
        try (Stream<Path> all = Files.walk(dir)) { for (Path x : all.sorted(Comparator.reverseOrder()).toList()) Files.delete(x); }
        System.out.println("smoke_java: OK " + Runtime.version());
    }
}
