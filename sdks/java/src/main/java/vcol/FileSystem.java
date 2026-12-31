package vcol;

import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** A file system inside one .vcol file: folders and files, rights, older versions, tenants. Calls of several threads wait for each other. The names of all options and results stand in
 *  porting/tools/fs/fs.h; options may be null. user: who asks, a name or a number; none: the administrator. Whoever writes this must have checked who it is: no password is asked for here. */
public final class FileSystem implements AutoCloseable {
    private long handle;

    private FileSystem(long handle) { this.handle = handle; }

    private static byte[] raw(String what, byte[] data, Map<String, ?> options, Object... more) {      // more: name, value, name, value ..; null: left out
        Map<String, Object> o = new LinkedHashMap<>();
        if (options != null) o.putAll(options);
        for (int k = 0; k < more.length; k += 2) if (more[k + 1] != null) o.put((String) more[k], more[k + 1]);
        o.put("do", what);
        return Native.fs(Native.utf8(Json.write(o)), data);
    }
    private static Object ask(String what, byte[] data, Map<String, ?> options, Object... more) {
        byte[] b = raw(what, data, options, more);
        return b == null || b.length == 0 ? null : Json.parse(Native.text(b));
    }
    private Object[] with(Object... more) {
        if (handle == 0) throw VcolException.argument("the file system is closed");
        Object[] a = Arrays.copyOf(more, more.length + 2);
        a[more.length] = "handle";
        a[more.length + 1] = handle;
        return a;
    }
    @SuppressWarnings("unchecked") private static Map<String, Object> map(Object o) { return (Map<String, Object>) o; }
    @SuppressWarnings("unchecked") private static List<Map<String, Object>> list(Object o) { return (List<Map<String, Object>>) o; }
    private static long number(Object o, String key) { return ((Number) map(o).get(key)).longValue(); }
    private static byte[] some(byte[] b) { return b == null ? new byte[0] : b; }

    /** A new one in a new file. options: mode (linux, mask8, mask16), perm. */
    public static void make(String file, Map<String, ?> options) { ask("make", null, options, "file", file); }
    public static FileSystem open(String file) { return open(file, null); }
    /** options: user, read_only, wait_ms, idle_ms, level. */
    public static FileSystem open(String file, Map<String, ?> options) { return new FileSystem(number(ask("open", null, options, "file", file), "handle")); }

    public synchronized Map<String, Object> stat(String path) { return map(ask("stat", null, null, with("path", path))); }
    /** What is in a folder, by name. options: after (a name), most. */
    public synchronized List<Map<String, Object>> list(String path, Map<String, ?> options) { return list(ask("list", null, options, with("path", path))); }
    public synchronized void folder(String path, Map<String, ?> options) { ask("folder", null, options, with("path", path)); }
    /** all: a folder with everything that is in it. */
    public synchronized void remove(String path, boolean all) { ask("remove", null, null, with("path", path, "all", all)); }
    public synchronized void move(String path, String to, boolean replace) { ask("move", null, null, with("path", path, "to", to, "replace", replace)); }
    public synchronized void link(String path, String target) { ask("link", null, null, with("path", path, "target", target)); }
    /** Another name for the same file. */
    public synchronized void name(String path, String to) { ask("name", null, null, with("path", path, "to", to)); }
    public synchronized void time(String path, long mtimeMs) { ask("time", null, null, with("path", path, "mtime_ms", mtimeMs)); }

    public synchronized byte[] read(String path) { return some(raw("read", null, null, with("path", path))); }
    /** count bytes from start on; fewer at the end of the file. */
    public synchronized byte[] read(String path, long start, long count) { return some(raw("read", null, null, with("path", path, "start", start, "count", count))); }
    /** A whole file, new or in the place of the old bytes. */
    public synchronized void put(String path, byte[] data) { ask("put", given(data), null, with("path", path)); }
    public synchronized void write(String path, long start, byte[] data) { ask("write", given(data), null, with("path", path, "start", start)); }
    public synchronized void cut(String path, long size) { ask("cut", null, null, with("path", path, "size", size)); }
    private static byte[] given(byte[] data) { if (data == null) throw VcolException.argument("bytes are missing"); return data; }

    public synchronized List<Map<String, Object>> attrs(String path) { return list(ask("attrs", null, null, with("path", path))); }
    public synchronized byte[] attr(String path, String name) { return some(raw("attr", null, null, with("path", path, "name", name))); }
    public synchronized void setAttr(String path, String name, byte[] data) { ask("attr_set", given(data), null, with("path", path, "name", name)); }
    public synchronized void removeAttr(String path, String name) { ask("attr_remove", null, null, with("path", path, "name", name)); }

    public synchronized List<Map<String, Object>> versions(String path) { return list(ask("versions", null, null, with("path", path))); }
    /** How many of each file, 0: none; a new one only when the last is older than gapMs. */
    public synchronized void keepVersions(int most, long gapMs) { ask("versions_keep", null, null, with("most", most, "gap_ms", gapMs)); }
    public synchronized long saveVersion(String path) { return number(ask("version_save", null, null, with("path", path)), "no"); }
    public synchronized byte[] readVersion(String path, long no) { return some(raw("version_read", null, null, with("path", path, "no", no))); }
    public synchronized void restoreVersion(String path, long no) { ask("version_restore", null, null, with("path", path, "no", no)); }
    /** null: all of them. */
    public synchronized void dropVersion(String path, Long no) { ask("version_drop", null, null, with("path", path, "no", no)); }

    public synchronized void perm(String path, String mode, long perm) { ask("perm", null, null, with("path", path, "mode", mode, "perm", perm)); }
    /** owner, group: a name or a number; group may be null. */
    public synchronized void owner(String path, Object owner, Object group) { ask("owner", null, null, with("path", path, "owner", owner, "group", group)); }
    public synchronized void policy(String path, long policy, boolean ownGrants) { ask("policy", null, null, with("path", path, "policy", policy, "own_grants", ownGrants)); }
    public synchronized List<Map<String, Object>> rules(String path) { return list(ask("rules", null, null, with("path", path))); }
    /** effect: grant, limit, deny. rights: read, write .. options: reach (this, below, both), from_ms, to_ms. */
    public synchronized long addRule(String path, Object principal, String effect, List<String> rights, Map<String, ?> options) {
        return number(ask("rule_add", null, options, with("path", path, "principal", principal, "effect", effect, "rights", rights)), "id");
    }
    public synchronized void removeRule(String path, long id) { ask("rule_remove", null, null, with("path", path, "id", id)); }
    /** Why somebody may do what they may do there. who null: the one who asks. */
    public synchronized Map<String, Object> why(String path, Object who) { return map(ask("why", null, null, with("path", path, "who", who))); }

    public synchronized List<Map<String, Object>> users() { return list(ask("users", null, null, with())); }
    /** options: kind (user, group, role), tenant, signin. */
    public synchronized long addUser(String name, Map<String, ?> options) { return number(ask("user_add", null, options, with("name", name)), "id"); }
    public synchronized void suspendUser(Object who, boolean suspended) { ask("user_suspend", null, null, with("who", who, "suspended", suspended)); }
    public synchronized List<Map<String, Object>> members() { return list(ask("members", null, null, with())); }
    /** options: from_ms, to_ms. */
    public synchronized void addMember(Object member, Object of, Map<String, ?> options) { ask("member_add", null, options, with("member", member, "of", of)); }
    public synchronized void removeMember(Object member, Object of) { ask("member_remove", null, null, with("member", member, "of", of)); }
    public synchronized List<Map<String, Object>> tenants() { return list(ask("tenants", null, null, with())); }
    /** options: bytes_most, entries_most. */
    public synchronized long addTenant(String name, Map<String, ?> options) { return number(ask("tenant_add", null, options, with("name", name)), "id"); }
    public synchronized void limitTenant(long id, long bytesMost, long entriesMost) { ask("tenant_limits", null, null, with("id", id, "bytes_most", bytesMost, "entries_most", entriesMost)); }
    public synchronized void suspendTenant(long id, boolean suspended) { ask("tenant_suspend", null, null, with("id", id, "suspended", suspended)); }
    public synchronized void removeTenant(long id) { ask("tenant_remove", null, null, with("id", id)); }

    /** What goes into the audit trail: read, change, look, must; an empty list: nothing. */
    public synchronized void log(List<String> what) { ask("log", null, null, with("what", what)); }
    @SuppressWarnings("unchecked") public synchronized List<String> logged() { return (List<String>) map(ask("log", null, null, with())).get("what"); }
    /** Code in a folder, kept with the git that the user has installed: what "on" once, then "make", "save", "log" .. options: "folder" and those of utils/versioning/external/git/git.h. */
    public synchronized Object git(String what, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>();
        if (options != null) o.putAll(options);
        o.put("do", what);
        return ask("git", null, null, with("ask", o));
    }
    /** Code in a folder, with the compilers that the user has installed: what "on" with the name "all" once, then "trust", "build", "test", "run" .. options: "folder" and those of
     *  utils/versioning/external/code/code.h. The program vcol sets the locks: it has to be named in VCOL_BOX. */
    public synchronized Object code(String what, Map<String, ?> options) {
        Map<String, Object> o = new LinkedHashMap<>();
        if (options != null) o.putAll(options);
        o.put("do", what);
        return ask("code", null, null, with("ask", o));
    }
    public synchronized void dataFiles(long most) { ask("data_files", null, null, with("most", most)); }
    public synchronized Map<String, Object> check(boolean quick) { return map(ask("check", null, null, with("quick", quick))); }
    public synchronized Map<String, Object> clean() { return map(ask("clean", null, null, with())); }
    public synchronized Map<String, Object> join() { return map(ask("join", null, null, with())); }
    public synchronized Map<String, Object> alike() { return map(ask("alike", null, null, with())); }

    @Override public synchronized void close() {
        long h = handle;
        handle = 0;
        if (h != 0) ask("close", null, null, "handle", h);
    }

    /** A task that looks after a file by itself. options: every_s (0: once), alike, join, clean, check. */
    public static Care care(String file, Map<String, ?> options) { return new Care(number(ask("care", null, options, "file", file), "care")); }
    public static final class Care implements AutoCloseable {
        private long id;
        private Care(long id) { this.id = id; }
        public synchronized Map<String, Object> state() { return map(ask("care_state", null, null, "care", id)); }
        /** Ends it between two steps, and waits for that. */
        @Override public synchronized void close() { long c = id; id = 0; if (c != 0) ask("care_stop", null, null, "care", c); }
    }
}
