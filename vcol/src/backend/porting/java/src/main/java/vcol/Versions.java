package vcol;

import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** The versions of a table, a database file or a set of partition files, as branches: sales.ver.lku and the folder sales.versions stand beside sales.vcol. A version is named by its number or a
 *  text: "dev" (the newest of a branch), a label, "dev~2" (two before), "" (the newest of the open branch); Table.open("sales.vcol@dev") reads one like a file. They have nothing to do with the
 *  versions inside one file (Vcol.versions). Nothing stays open between calls. The names of all options and results stand in porting/tools/version/version.h; null: not given. */
public final class Versions {
    private final String path;

    public Versions(String path) { this.path = path; }
    public String path() { return path; }

    /** options: branch, author, note, most_diffs, most_percent, ecc. */
    public static Versions init(String path, Map<String, ?> options) { Versions v = new Versions(path); v.ask("init", options); return v; }
    public static boolean exist(String path) { return Boolean.TRUE.equals(new Versions(path).ask("is", null)); }

    private static Object run(boolean perms, String what, String path, Map<String, ?> options, Object... more) {      // more: name, value, name, value ..; null: left out
        Map<String, Object> o = new LinkedHashMap<>();
        if (options != null) o.putAll(options);
        for (int k = 0; k < more.length; k += 2) if (more[k + 1] != null) o.put((String) more[k], more[k + 1]);
        o.put("do", what); o.put("path", path);
        byte[] b = Native.family(perms, Native.must(Json.write(o)));
        return b == null || b.length == 0 ? null : Json.parse(Native.text(b));
    }
    static Map<String, Object> perms(String what, String path, Map<String, ?> options) { return map(run(true, what, path, options)); }
    /** Any call of tools/version/version.h by its name; more: names and values, one after the other. */
    public Object ask(String what, Map<String, ?> options, Object... more) { return run(false, what, path, options, more); }
    @SuppressWarnings("unchecked") private static Map<String, Object> map(Object o) { return (Map<String, Object>) o; }
    @SuppressWarnings("unchecked") private static List<Map<String, Object>> list(Object o) { return (List<Map<String, Object>>) o; }
    private static long number(Object o) { return ((Number) o).longValue(); }

    public long find(Object version) { return number(map(ask("find", null, "version", version)).get("version")); }
    public List<Map<String, Object>> tables(Object version) { return list(ask("tables", null, "version", version)); }
    /** For Table.open; null: the table has no rows. table, database: null for the only one. */
    public String address(Object version, String table, String database) { return (String) map(ask("address", null, "version", version, "table", table, "database", database)).get("address"); }
    public Table open(Object version, String table, String database) { String a = address(version, table, database); if (a == null) throw VcolException.argument("the table has no rows in this version"); return Table.open(a); }
    /** A complete ordinary file: "path", "temporary" (then remove it after use). */
    public Map<String, Object> file(Object version) { return map(ask("file", null, "version", version)); }
    public void export(String to, Object version, boolean replace) { ask("export", null, "to", to, "version", version, "replace", replace); }
    /** The file to change; commit makes a version of it. */
    public String work(String branch) { return (String) map(ask("work", null, "branch", branch)).get("path"); }
    /** "version", "changed". options: branch, author, complete, checkpoint. */
    public Map<String, Object> commit(String note, Map<String, ?> options) { return map(ask("commit", options, "note", note)); }
    /** The working file is as the newest version again. options: branch, database, table. */
    public void discard(Map<String, ?> options) { ask("discard", options); }
    public void branch(String name, Object from) { ask("branch", null, "name", name, "from", from); }
    public void rename(String name, String to) { ask("rename", null, "name", name, "to", to); }
    public void delete(String name, boolean force) { ask("delete", null, "name", name, "force", force); }
    /** It only takes merges. */
    public void protect(String name, boolean on) { ask(on ? "protect" : "unprotect", null, "name", name); }
    public void close(String name, boolean on) { ask(on ? "close" : "reopen", null, "name", name); }
    /** The branch that is meant when none is named. */
    public void switchTo(String name) { ask("switch", null, "name", name); }
    public void reset(String name, Object from, boolean force) { ask("reset", null, "name", name, "from", from, "force", force); }
    public void label(String name, Object version) { ask("label", null, "name", name, "version", version); }
    public void unlabel(String name) { ask("unlabel", null, "name", name); }
    /** clean never takes it. */
    public void keep(Object version, boolean on) { ask("keep", null, "version", version, "on", on); }
    /** options: most_diffs, most_percent. */
    public void limits(Map<String, ?> options) { ask("limits", options); }
    public Map<String, Object> status(String branch) { return map(ask("status", null, "branch", branch)); }
    /** options: most, all, table. */
    public List<Map<String, Object>> log(Object version, Map<String, ?> options) { return list(ask("log", options, "version", version)); }
    public Map<String, Object> show(Object version) { return map(ask("show", null, "version", version)); }
    public List<Map<String, Object>> branches() { return list(ask("branches", null)); }
    public List<Map<String, Object>> labels() { return list(ask("labels", null)); }
    /** "same", "details". options: work (instead of to: the working file of this branch), database, table, rows, most. */
    public Map<String, Object> diff(Object from, Object to, Map<String, ?> options) { return map(ask("diff", options, "from", from, "to", to)); }
    /** The version that changed this cell last. options: version, database. */
    public Map<String, Object> who(String table, String column, long row, Map<String, ?> options) { return map(ask("who", options, "table", table, "column", column, "row", row)); }
    /** "version", "versions", "conflicts", "waits", "forward". waits: nothing has changed yet: conflicts, resolve, then finish or stop. options: note, author, prefer ("ask", "ours", "theirs"), dry, force. */
    public Map<String, Object> merge(Object version, String into, Map<String, ?> options) { return map(ask("merge", options, "version", version, "into", into)); }
    public Map<String, Object> rebase(Object onto, String into, Map<String, ?> options) { return map(ask("rebase", options, "onto", onto, "into", into)); }
    public Map<String, Object> pick(Object version, String into, Map<String, ?> options) { return map(ask("pick", options, "version", version, "into", into)); }
    public Map<String, Object> revert(Object version, String into, Map<String, ?> options) { return map(ask("revert", options, "version", version, "into", into)); }
    public Map<String, Object> squash(Object version, String into, Map<String, ?> options) { return map(ask("squash", options, "version", version, "into", into)); }
    /** "open": how many, "conflicts": all of them. */
    public Map<String, Object> conflicts(String branch) { return map(ask("conflicts", null, "branch", branch)); }
    /** take ("ours", "theirs") or value; which: all, n, or table with column, row, database -> how many are left. */
    public long resolve(Map<String, ?> options) { return number(map(ask("resolve", options)).get("left")); }
    public Map<String, Object> finish(String branch) { return map(ask("finish", null, "branch", branch)); }
    public void stop(String branch) { ask("stop", null, "branch", branch); }
    public Map<String, Object> stash(String note, String branch) { return map(ask("stash", null, "note", note, "branch", branch)); }
    public Map<String, Object> stashes() { return map(ask("stashes", null)); }
    public Map<String, Object> unstash(String name, String branch) { return map(ask("unstash", null, "name", name, "branch", branch)); }
    public Map<String, Object> unstashDrop(String name) { return map(ask("unstash_drop", null, "name", name)); }
    /** options: days, dry, deep. */
    public Map<String, Object> clean(Map<String, ?> options) { return map(ask("clean", options)); }
    public void complete(Object version) { ask("complete", null, "version", version); }
    /** "bad": how many, "details". version null: all. */
    public Map<String, Object> verify(Object version) { return map(ask("verify", null, "version", version)); }
    /** The lookup file is lost: made again from the version files. */
    public Object rebuild() { return ask("rebuild", null); }
    /** These rows leave EVERY version. where: [column, op, value, value2] each. options: any, database, table. */
    public Map<String, Object> purge(List<List<Object>> where, Map<String, ?> options) { return map(ask("purge", options, "where", where)); }
}
