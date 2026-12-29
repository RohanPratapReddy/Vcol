package vcol;

import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** A whole folder as one file, which can be read and changed while it stays packed. Calls of several threads wait for each other. The names of all options and results stand in
 *  porting/tools/archive/archive.h; options may be null. Reports have "notes": files with which something went wrong while the rest was done. */
public final class Archive implements AutoCloseable {
    private long handle;

    private Archive(long handle) { this.handle = handle; }

    private static byte[] raw(String what, byte[] data, Map<String, ?> options, Object... more) {      // more: name, value, name, value ..; null: left out
        Map<String, Object> o = new LinkedHashMap<>();
        if (options != null) o.putAll(options);
        for (int k = 0; k < more.length; k += 2) if (more[k + 1] != null) o.put((String) more[k], more[k + 1]);
        o.put("do", what);
        return Native.archive(Native.utf8(Json.write(o)), data);
    }
    private static Object ask(String what, byte[] data, Map<String, ?> options, Object... more) {
        byte[] b = raw(what, data, options, more);
        return b == null || b.length == 0 ? null : Json.parse(Native.text(b));
    }
    private Object[] with(Object... more) {
        if (handle == 0) throw VcolException.argument("the archive is closed");
        Object[] a = Arrays.copyOf(more, more.length + 2);
        a[more.length] = "handle";
        a[more.length + 1] = handle;
        return a;
    }
    @SuppressWarnings("unchecked") private static Map<String, Object> map(Object o) { return (Map<String, Object>) o; }
    @SuppressWarnings("unchecked") private static List<Map<String, Object>> list(Object o) { return (List<Map<String, Object>>) o; }

    /** Packs the folder dir into a new file. Every file comes back byte for byte; that is proved before the file is there. */
    public static Map<String, Object> pack(String dir, String path, Map<String, ?> options) { return map(ask("pack", null, options, "from", dir, "path", path)); }
    /** As small as a new one; to: into another file, null: in its place. Nobody may have it open. */
    public static void repack(String path, String to, Map<String, ?> options) { ask("repack", null, options, "path", path, "to", to); }
    public static boolean isArchive(String path) { return Boolean.TRUE.equals(ask("is", null, null, "path", path)); }

    public static Archive open(String path) { return open(path, false, null); }
    /** write: for changes too. One from somebody else: options untrusted (true), and seal_keys, seal_password, need_seal, min_seal; a process that is locked in reads it then (Vcol.boxProgram). */
    public static Archive open(String path, boolean write, Map<String, ?> options) {
        return new Archive(((Number) map(ask("open", null, options, "path", path, "write", write)).get("handle")).longValue());
    }

    /** What is in the folder name, "": the root. depth 0: everything below it, 1: only what is right in it. */
    public synchronized List<Map<String, Object>> list(String name, int depth) { return list(ask("list", null, null, with("name", name, "depth", depth))); }
    public synchronized Map<String, Object> stat(String name) { return map(ask("stat", null, null, with("name", name))); }
    /** Names that fit: * stays in one folder, ** does not. */
    public synchronized List<Map<String, Object>> find(String pattern) { return list(ask("find", null, null, with("pattern", pattern))); }
    /** The lines that hold text. options: name (a folder), nocase, binary, most. */
    public synchronized List<Map<String, Object>> grep(String text, Map<String, ?> options) { return list(ask("grep", null, options, with("text", text))); }
    /** A whole file. Only what it needs is unpacked. */
    public synchronized byte[] read(String name) { byte[] b = raw("read", null, null, with("name", name)); return b == null ? new byte[0] : b; }
    /** count bytes from start on; fewer at the end of the file. */
    public synchronized byte[] read(String name, long start, long count) {
        byte[] b = raw("read", null, null, with("name", name, "start", start, "count", count));
        return b == null ? new byte[0] : b;
    }
    /** Adds or replaces a file. options: mode, mtime_ms, only_if (the "content" it must have now), .. */
    public synchronized Map<String, Object> put(String name, byte[] data, Map<String, ?> options) {
        if (data == null) throw VcolException.argument("bytes are missing");
        return map(ask("put", data, options, with("name", name)));
    }
    /** Adds or replaces a file, or a folder with all in it, from the disk. */
    public synchronized Map<String, Object> putFrom(String name, String from, Map<String, ?> options) { return map(ask("put", null, options, with("name", name, "from", from))); }
    /** Files, and folders with all in them. */
    public synchronized Map<String, Object> remove(String... names) { return map(ask("remove", null, null, with("names", List.of(names)))); }
    public synchronized void move(String from, String to) { ask("move", null, null, with("from", from, "to", to)); }
    /** names, or everything when there are none, into the folder dir. options: replace, links_out, restore, setuid, flat. */
    public synchronized Map<String, Object> unpack(String dir, Map<String, ?> options, String... names) {
        return map(ask("unpack", null, options, with("to", dir, "names", names.length == 0 ? null : List.of(names))));
    }
    public synchronized Map<String, Object> info() { return map(ask("info", null, null, with())); }
    /** Every byte; damaged files are in the notes. */
    public synchronized Map<String, Object> test() { return map(ask("test", null, null, with())); }
    /** The bytes of removed files leave the archive now. */
    public synchronized Map<String, Object> clean() { return map(ask("clean", null, null, with())); }
    /** The newest state from now on. true: it is another one. */
    public synchronized boolean refresh() { return Boolean.TRUE.equals(ask("refresh", null, null, with())); }

    /** All changes of f are one: all or nothing. What f throws takes them back. VcolException.Code.CONFLICT: somebody changed the same files: begin again. */
    public synchronized void change(Runnable f) {
        ask("begin", null, null, with());
        try { f.run(); ask("commit", null, null, with()); }
        catch (Throwable e) { try { ask("rollback", null, null, with()); } catch (VcolException x) { e.addSuppressed(x); } throw e; }
    }
    /** Removed bytes leave the file now at the latest. */
    @Override public synchronized void close() {
        if (handle == 0) return;
        Object[] a = with();
        handle = 0;
        ask("close", null, null, a);
    }
}
