package vcol;

import java.lang.reflect.Array;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.Callable;
import java.util.concurrent.CancellationException;
import java.util.concurrent.CompletableFuture;

/** The workers of the library: whole tasks in its own threads. The names of all tasks, of their options and results stand in workers/workport.h. */
public final class Workers {
    private Workers() { }

    private static final int START = 1, NEXT = 3, CANCEL = 4, STATE = 6, LIMITS = 7, DRAIN = 8, END = 9;
    private static final Map<Long, Task> open = new HashMap<>();
    private static boolean working;
    static {                                                                // everything that was started is done before the JVM ends
        try { Runtime.getRuntime().addShutdownHook(new Thread(() -> call(END, null), "vcol end")); }
        catch (IllegalStateException e) { /* it ends already */ }
    }

    private static String call(int what, Map<String, ?> options) { return Native.text(Native.work(what, options == null ? null : Native.utf8(Json.write(options)))); }
    @SuppressWarnings("unchecked")
    private static Map<String, Object> ask(int what, Map<String, ?> options) { return (Map<String, Object>) Json.parse(call(what, options)); }

    /** Its result, as Json.parse gives it. A failed one ends with a VcolException, a cancelled one with a CancellationException. */
    public static final class Task extends CompletableFuture<Object> {
        private long number;
        public long number() { return number; }

        /** true: it had not begun, and will not. One that has begun goes on: a change is never broken off. */
        @Override public boolean cancel(boolean mayInterruptIfRunning) {
            if (isDone()) return isCancelled();
            try { return Boolean.TRUE.equals(ask(CANCEL, Map.of("task", number)).get("cancelled")) && super.cancel(false); }
            catch (VcolException e) { return false; }                       // its result is on the way
        }
    }

    /** What a frontend like a spreadsheet asks for: formulas, filters, sorting, groups, pivots, lookups and the data of charts, over a table of any size. The file is only read.
     *  Map.of("do", "catalog") names all functions, steps, conditions and charts, and needs no path (null). Commands and answers: utils/blocks/blocks.h. It waits; start("blocks", ..) does not. */
    public static Object blocks(String path, Map<String, ?> command) {
        Map<String, Object> o = new LinkedHashMap<>();
        o.put("command", command);
        if (path != null) o.put("path", path);
        return start("blocks", o).join();
    }
    /** What lies in the Config.vcol of a folder, the file that holds what belongs to its data. path: the folder or a file in it. what: "list", "check", "out" (name, to), "take" (name), "drop" (name) or
     *  "tidy": utils/config/config.h. It waits. */
    public static Object config(String what, String path, Map<String, ?> options) { return asked("config", what, path, options); }
    /** NAME.pkg.vcol, data and all that belongs to them as one file. what: "pack" (what, to, part, logs ..), "list", "check", "unpack" (path, to) or "join": utils/package/package.h. It waits. */
    public static Object pack(String what, Map<String, ?> options) { return asked("package", what, null, options); }
    /** A Vcol file that lies in another one. what: "info", "verify", "open" (a name that everything that reads takes in this process) or "close"; options: path, place ("files.data[7]"), name:
     *  utils/nested/nested.h. It waits. */
    public static Object nested(String what, Map<String, ?> options) { return asked("nested", what, null, options); }
    /** When waiting changes are saved, for a file ("path" in options) or as the default. what: "show", "on", "off", "set" or "reset"; "after_ms", "every_ms". See utils/autosave/autosave.h. */
    public static Object autosave(String what, Map<String, ?> options) { return asked("autosave", what, null, options); }
    /** Files that are no tables, to look at and to change: Markdown, bytes, texts, Word, PDF. what: "open" (path, place, kind, change) gives "view", a number for "ask" (view, ask) and "close" (view, drop);
     *  also "kind" and "list". See utils/viewing/viewing.h and the headers in utils/viewers. */
    public static Object view(String what, Map<String, ?> options) { return asked("view", what, null, options); }
    /** Files in a .vcol, opened in other programs of this computer and brought back. what: "apps", "open", "list", "state", "take" or "close". See utils/viewers/linker.h. */
    public static Object link(String what, Map<String, ?> options) { return asked("link", what, null, options); }
    /** Documents, tables and slides through a LibreOffice that the user has installed and switched on. what: "state", "on", "off", "kinds", "convert" (path, out), "view" or "close".
     *  See utils/viewers/external/libreoffice/libreoffice.h. */
    public static Object office(String what, Map<String, ?> options) { return asked("office", what, null, options); }
    /** Films and sounds through an ffmpeg of the user. See utils/viewers/external/ffmpeg/ffmpeg.h. */
    public static Object ffmpeg(String what, Map<String, ?> options) { return asked("ffmpeg", what, null, options); }
    /** Patterns in texts, files, archives, file systems, tables and their versions: check, find, count, replace. See utils/viewers/regex/regex.h. */
    public static Object search(String what, Map<String, ?> options) { return asked("search", what, null, options); }
    /** Seals of files: who wrote it, unchanged since, and hidden or encrypted if wanted. what: "keygen" (key, pub), "seal" (path, key; to, level, out), "info", "check", "unseal" (path, key), "open" (path, key): a name that everything that reads takes, "close" (seal) or "forget". See porting/tools/connect/connect.h. It waits. */
    public static Object seals(String what, Map<String, ?> options) { return asked("seal", what, null, options); }
    /** The encrypted file of users: "place", "init", "list", "add", "set", "remove", "check" (user, password), "rekey", "providers", "provider", "remove_provider", "protect", "unprotect" (path) and "unlock" (path); all but place with key. See porting/tools/connect/connect.h. It waits. */
    public static Object users(String what, Map<String, ?> options) { return asked("users", what, null, options); }
    /** Live copies of a database file: "init" (path, node), "status", "wait", "promote", "leave", "serve" (path, socket) and "follow" (path, node, socket) until "stop" (replica), "list". See porting/tools/connect/connect.h. It waits. */
    public static Object replica(String what, Map<String, ?> options) { return asked("replica", what, null, options); }
    /** A folder of files as one table with its states: "list", "read", "add", "remove", "compact", "vacuum"; "files" below folders such as day=2026-12-30, and "name" for such a folder. See porting/tools/connect/connect.h. It waits. */
    public static Object folder(String what, Map<String, ?> options) { return asked("folder", what, null, options); }
    /** The file system in a .vcol file as a folder of this computer: "open" (path, at), "close" (mount or at), "list". See porting/tools/connect/connect.h. It waits. */
    public static Object mount(String what, Map<String, ?> options) { return asked("mount", what, null, options); }
    /** A lock that runs out by itself: "take" (path, ms), "renew", "check", "drop" (lease). See porting/tools/connect/connect.h. It waits. */
    public static Object lease(String what, Map<String, ?> options) { return asked("lease", what, null, options); }
    /** Values from task to task, first in, first out: "new" (size), "send" (channel, value, ms), "receive" (channel, ms), "close", "free". See porting/tools/connect/connect.h. It waits. */
    public static Object channel(String what, Map<String, ?> options) { return asked("channel", what, null, options); }
    /** Files by their age: path, rules [{files, days, then: "remove", "move" (to), "compact" or "tell"}]; only with apply something is changed. Files of a dataset or of a set are never touched. See porting/tools/connect/connect.h. It waits. */
    public static Object tidy(Map<String, ?> options) { return asked("tidy", null, null, options); }
    /** Parts of one tree or graph of a table, without reading its whole column: "tree", "children", "subtree", "values", "graph", "near", "touching"; path, column, row, node. See porting/tools/connect/connect.h. It waits. */
    public static Object nodes(String what, Map<String, ?> options) { return asked("nodes", what, null, options); }
    /** A file on another computer, read there in place: "open" (address, key, server, path) gives a name that everything that reads takes, until "close" (far). See porting/tools/connect/connect.h. It waits. */
    public static Object far(String what, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("do", what);
        return start("net", o).join();
    }
    /** A state machine in a cell, what its definition says; nothing is run: "next" (path, column, row, state; event, value or waited_ms) or "doubts". See porting/tools/connect/parts.h. It waits. */
    public static Object machine(String what, Map<String, ?> options) { return asked("machine", what, null, options); }
    /** Trees and graphs of other programs: "in" (from, path), "out" (path, to), "of" (edges, nodes, path): a graph from tables, "tree" (parents, path). Nothing in such a file is run. See porting/tools/connect/parts.h. It waits. */
    public static Object graphs(String what, Map<String, ?> options) { return asked("graphs", what, null, options); }
    /** About a table or a file: "schema", "personal", "compare" (with), "check" (schema), "advice", "note", "set_note", "undo", "split" (to, rows), "domain", "phone", "yaml", "keygen" (key, pub), "crash" (to), "crash_off". See porting/tools/connect/parts.h. It waits. */
    public static Object about(String what, Map<String, ?> options) { return asked("about", what, null, options); }
    /** The add-ons that the user has: "list", "table", "test", "off", "remove" (name) or "run" (name, operation, path). Only the program vcol takes one in or switches it on. See porting/tools/connect/parts.h. It waits. */
    public static Object addon(String what, Map<String, ?> options) { return asked("addon", what, null, options); }
    /** Many files at the same time: "check", "verify", "digest" or "count"; paths, or path (a folder) with pattern. See porting/tools/connect/parts.h. It waits. */
    public static Object files(String what, Map<String, ?> options) { return asked("files", what, null, options); }
    /** Which file it is, whatever it is called. what: "show", or "new": one of two copies made by hand becomes a file of its own. See utils/identity/identity.h. It waits. */
    public static Object identity(String what, String path) { return beside("identity", what, path, Map.of()); }

    /** What was done with a file and how that went. what: "on", "off", "state", "list" (limit, level, from, to), "flush" or "discard". See utils/filelog/filelog.h. It waits. */
    public static Object filelog(String what, String path, Map<String, ?> options) { return beside("filelog", what, path, options); }

    /** What people say about an archive, versions or a file system. what: "list" (of, check), "get" (number), "save" (revision, objects) or "drop" (revision, numbers). See utils/notes/notes.h. It waits. */
    public static Object descriptions(String what, String path, Map<String, ?> options) { return beside("descriptions", what, path, options); }

    private static Object beside(String op, String what, String path, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("path", path);
        return asked(op, what, null, o);
    }

    private static Object asked(String op, String what, String path, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        if (what != null) o.put("do", what);
        return start(op, path == null ? Map.of("command", o) : Map.of("path", path, "command", o)).join();
    }

    /** What people say about the data of a file: descriptions of its tables, summaries, inputs, sheets and pages, beside it in NAME.dvcol. what: "list" (check), "get" (number), "uses" (number),
     *  "save" (revision, objects), "drop" (revision, numbers, anyway) or "rename" (revision; number or table and column; to). Commands and answers: utils/dataset/dataset.h. It waits. */
    public static Object dataset(String what, String path, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("do", what);
        return start("dataset", Map.of("path", path, "command", o)).join();
    }
    /** Workbooks of Excel. what: "sheets" (from), "import" (from, path; sheet, table, database, every, no_names) or "export" (path, to; tables, columns, count, database, cut, replace). It waits. */
    public static Object excel(String what, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("do", what);
        return start("excel", o).join();
    }
    /** The tables of one plain file. what: "list", "add" (table; rows or from), "drop" (table), "rename" (table, to), "pack" (files; append, replace) or "unpack" (to; tables, replace).
     *  Options and answers: db/tables.h. Vcol.tableAddress(path, "main", table) is the path under which one of them is read and written like a file. It waits; start("tables", ..) does not. */
    public static Object tables(String what, String path, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("do", what);
        o.put("path", path);
        return start("tables", o).join();
    }
    /** What was done to a file, kept beside it in NAME.vcol.hist; a file has none until it is switched on. what: "on" (most), "off", "state" or "list" (table, kind, who, from, to, skip, limit), the newest
     *  first. Options and answers: utils/history/history.h. It waits; start("history", ..) does not. */
    public static Object history(String what, String path, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("do", what);
        o.put("path", path);
        return start("history", o).join();
    }
    /** Tables cut into many files, by rows, by columns or both. path: the lookup file of the set, NAME.ptn.lku. what: "write" (table; rows or from; split, column_sets), "append", "update" (start),
     *  "delete" (ids, or start and count), "read" (columns, ids or start and count), "export" (to), "where", "pack" (files: all their tables into one file of the set), "list", "create", "limits", "clean" or "rebuild".
     *  Options and answers: utils/partitions/sets.h. It waits; start("partitions", ..) does not. */
    public static Object partitions(String what, String path, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("do", what);
        o.put("path", path);
        return start("partitions", o).join();
    }
    /** Starts a task and returns at once: start("append", Map.of("path", "sales.vcol", "rows", List.of(Map.of("id", 7)))).get(). Changes of one file are done in the order in which
     *  they were started. VcolException.Code.BUSY: too much is waiting; try again later. */
    public static Task start(String op, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>(options);
        o.put("op", op);
        o.put("next", true);
        Task t = new Task();
        synchronized (open) {                                               // its result cannot be looked for before it is in the map
            t.number = ((Number) ask(START, o).get("task")).longValue();
            open.put(t.number, t);
            if (!working) {
                Thread w = new Thread(Workers::results, "vcol work");
                w.setDaemon(true);
                w.start();
                working = true;
            }
        }
        return t;
    }

    private static void results() {                                         // one thread takes all results; it ends when there is no task left
        try {
            while (true) {
                Map<String, Object> r = ask(NEXT, null);
                Task t;
                synchronized (open) {
                    t = r.containsKey("task") ? open.remove(((Number) r.get("task")).longValue()) : null;
                    if (!r.containsKey("task") && open.isEmpty()) { working = false; return; }
                }
                if (t == null) continue;
                if (Boolean.TRUE.equals(r.get("ok"))) t.complete(r.get("result"));
                else if ("cancelled".equals(r.get("name"))) t.completeExceptionally(new CancellationException("cancelled"));
                else t.completeExceptionally(new VcolException(Native.utf8((String) r.get("error")), ((Number) r.get("code")).intValue(), null));
            }
        } catch (RuntimeException e) {
            synchronized (open) {
                working = false;
                for (Task t : open.values()) t.completeExceptionally(e);
                open.clear();
            }
        }
    }

    /* ---- any call as a task */

    /** What the threads of the library call. */
    interface Job { void run(); void over(long code); }

    /** Its result, or what the function threw. */
    public static final class Call<T> extends CompletableFuture<T> implements Job {
        private final Callable<T> f;
        private volatile long number;
        private T value;
        private Throwable error;
        private boolean ran;
        private Call(Callable<T> f) { this.f = f; }
        @Override public void run() {
            ran = true;
            try { value = f.call(); } catch (Throwable e) { error = e; }
        }
        @Override public void over(long code) {
            if (!ran) super.cancel(false); else if (error != null) completeExceptionally(error); else complete(value);
        }
        /** true: it had not begun, and will not. */
        @Override public boolean cancel(boolean mayInterruptIfRunning) {
            if (isDone()) return isCancelled();
            try { return Boolean.TRUE.equals(ask(CANCEL, Map.of("task", number)).get("cancelled")); }
            catch (VcolException e) { return false; }
        }
    }

    /** Any call of this package on a thread of the library, with its arrays as they are: submit(() -> table.read("price"), null).get(). What f uses is not copied: do not change it
     *  before the end; the calls below copy it. options, or null: "path" (tasks of one path run one after the other), "order", "priority", "first", "bytes": held for it; without it the free memory of the
     *  computer decides. VcolException.Code.BUSY: too much is waiting; try again when some are done. */
    public static <T> Call<T> submit(Callable<T> f, Map<String, ?> options) {
        Call<T> c = new Call<>(f);
        c.number = ((Number) ((Map<?, ?>) Json.parse(Native.text(Native.submit(c, options == null ? null : Native.utf8(Json.write(options)))))).get("task")).longValue();
        return c;
    }

    private static Object own(Object x) {                                   // arrays, and arrays of arrays, as they are now
        if (x == null || !x.getClass().isArray()) return x;
        int n = Array.getLength(x);
        Object y = Array.newInstance(x.getClass().getComponentType(), n);
        if (x instanceof Object[] from) for (int k = 0; k < n; k++) ((Object[]) y)[k] = own(from[k]);
        else System.arraycopy(x, 0, y, 0, n);
        return y;
    }
    private static long size(Object x) {
        if (x == null || !x.getClass().isArray()) return 0;
        long n = Array.getLength(x);
        if (x instanceof Object[] a) { for (Object y : a) n += size(y); return n; }
        return x instanceof byte[] || x instanceof boolean[] ? n : x instanceof short[] || x instanceof char[] ? 2 * n : x instanceof int[] || x instanceof float[] ? 4 * n : 8 * n;
    }
    private static Call<Long> write(int how, String path, WriteOptions options, Column... columns) {
        byte[] p = Native.must(path);
        Object[] c = (Object[]) own(Column.raw(columns)), o = (Object[]) own(WriteOptions.raw(options));
        return submit(() -> Native.write(how, p, c, o), Map.of("path", path, "bytes", size(c)));
    }
    /** As in Vcol, but they return at once: the columns are copied before and may be changed, and changes of one file are done in the order in which they were started. */
    public static Call<Long> write(String path, WriteOptions options, Column... columns) { return write(0, path, options, columns); }
    public static Call<Long> append(String path, WriteOptions options, Column... columns) { return write(1, path, options, columns); }
    public static Call<Long> appendColumns(String path, WriteOptions options, Column... columns) { return write(2, path, options, columns); }
    public static Call<Long> apply(String path, WriteOptions options, Change... changes) {
        byte[] p = Native.must(path);
        Object[] c = new Object[changes.length], o = (Object[]) own(WriteOptions.raw(options));
        for (int k = 0; k < c.length; k++) c[k] = own(changes[k].raw);
        return submit(() -> Native.apply(p, c, o), Map.of("path", path, "bytes", size(c)));
    }

    /** How many threads and tasks there are, and how many may run now: that follows what others leave free. */
    public static Map<String, Object> state() { return ask(STATE, null); }
    /** The most that is taken, whatever is free. 0: as measured. */
    public static void limits(int calculate, int wait, long bytes) { call(LIMITS, Map.of("calculate", calculate, "wait", wait, "bytes", bytes)); }
    /** Until everything that was started is done, -1: as long as it takes -> how many tasks are left when the time is over. */
    public static long drain(long millis) { return ((Number) ask(DRAIN, Map.of("ms", millis)).get("left")).longValue(); }
}
