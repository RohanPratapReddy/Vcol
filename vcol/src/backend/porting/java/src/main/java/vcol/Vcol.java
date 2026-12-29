package vcol;

import java.time.Instant;
import java.util.ArrayList;
import java.util.List;

/** The functions on whole files. Options may be null everywhere. Changes give the number of the version they made, 0: none. */
public final class Vcol {
    private Vcol() { }

    /** The table as it was right before change `version`; rows: touched by it. */
    public record Version(long version, long rows, long bytes, Instant time, boolean pending, String what, String label, String scope, Instant until) { }
    public record Pending(long changes, long bytes) { }

    public static void write(String path, WriteOptions options, Column... columns) { Native.write(0, Native.must(path), Column.raw(columns), WriteOptions.raw(options)); }
    public static void write(String path, Column... columns) { write(path, null, columns); }
    public static long append(String path, WriteOptions options, Column... columns) { return Native.write(1, Native.must(path), Column.raw(columns), WriteOptions.raw(options)); }
    public static long appendColumns(String path, WriteOptions options, Column... columns) { return Native.write(2, Native.must(path), Column.raw(columns), WriteOptions.raw(options)); }

    /** Many changes as one: all of them or none, and at most one version. */
    public static long apply(String path, WriteOptions options, Change... changes) {
        Object[] c = new Object[changes.length];
        for (int k = 0; k < c.length; k++) c[k] = changes[k].raw;
        return Native.apply(Native.must(path), c, WriteOptions.raw(options));
    }
    public static long upsert(String path, String key, WriteOptions options, Column... columns) { return apply(path, options, Change.upsert(key, columns)); }
    public static long updateRows(String path, long[] rows, WriteOptions options, Column... columns) { return apply(path, options, Change.update(rows, columns)); }
    public static long deleteRows(String path, WriteOptions options, long... rows) { return apply(path, options, Change.delete(rows)); }
    public static long dropColumns(String path, WriteOptions options, String... names) { return Native.dropColumns(Native.must(path), Native.utf8(names), WriteOptions.raw(options)); }

    /** Folds waiting changes in and writes the file again. */
    public static void compact(String path, WriteOptions options) { Native.maintain(0, Native.must(path), 0, null, WriteOptions.raw(options)); }
    /** Removes the versions below `before`, from the bytes too. */
    public static void dropVersions(String path, long before) { Native.maintain(1, Native.must(path), before, null, null); }
    /** Writes all history as small as possible. deep: how many differences reading an old value may undo, 0: 16. */
    public static void packVersions(String path, long deep) { Native.maintain(2, Native.must(path), deep, null, null); }
    /** Makes the table, or the cells of a saved scope (or null), what it was right before change `version`. */
    public static long restore(String path, long version, String scope, WriteOptions options) { return Native.maintain(3, Native.must(path), version, Native.utf8(scope), WriteOptions.raw(options)); }

    public static List<Version> versions(String path) {
        Object[] a = Native.versions(Native.must(path));
        List<Version> l = new ArrayList<>();
        for (int k = 0; k + 3 < a.length; k += 4) {
            long[] x = (long[]) a[k];
            l.add(new Version(x[0], x[1], x[2], time(x[3]), x[4] != 0, Native.text((byte[]) a[k + 1]), Native.text((byte[]) a[k + 2]), Native.text((byte[]) a[k + 3]), x[5] == 0 ? null : time(x[5])));
        }
        return l;
    }
    private static Instant time(long t) { return Instant.ofEpochMilli(t); }

    public static Pending changesPending(String path) { long[] x = Native.changesPending(Native.must(path)); return new Pending(x[0], x[1]); }
    /** What differs between two versions (0: now), as JSON. scope: or null. */
    public static String diff(String path, long from, long to, String scope) { return Native.text(Native.diff(Native.must(path), from, to, Native.utf8(scope))); }
    /** The saved scopes, as JSON. */
    public static String scopes(String path) { return Native.text(Native.scopes(Native.must(path))); }

    /** A CSV file with a head line into a new table -> its rows. */
    public static long fromCsv(String source, String path, WriteOptions options) { return Native.importText(Native.must(source), Native.must(path), false, WriteOptions.raw(options)); }
    public static long fromJsonLines(String source, String path, WriteOptions options) { return Native.importText(Native.must(source), Native.must(path), true, WriteOptions.raw(options)); }

    /** What may be done with a file: "permissions" ("rwacduvp"), "name", "bits", "versions_inside", "signed", "sealed", "files", "differ". These bits keep programs from mistakes, not people
     *  from the file. */
    public static java.util.Map<String, Object> permissions(String path) { return Versions.perms("get", path, null); }
    /** options: to, allow, deny (a name such as "readonly", or letters), versions_inside, drop_versions, now, unsign. */
    public static java.util.Map<String, Object> setPermissions(String path, java.util.Map<String, ?> options) { return Versions.perms("set", path, options); }
    public static java.util.Map<String, Object> setPermissions(String path, String to) { return setPermissions(path, java.util.Map.of("to", to)); }

    public static void fecAdd(String path, int percent) { Native.fec(0, Native.must(path), percent); }
    /** How many pieces are damaged. */
    public static int fecVerify(String path) { return Native.fec(1, Native.must(path), 0); }
    /** How many pieces were repaired; fix false: could be. */
    public static int fecRepair(String path, boolean fix) { return Native.fec(2, Native.must(path), fix ? 1 : 0); }

    /** Two files with a new key -> its fingerprint. password: or null. */
    public static String keygen(String privateKey, String publicKey, String password) { return Native.text(Native.keygen(Native.must(privateKey), Native.must(publicKey), Native.utf8(password))); }
    /** A signature in a file of its own -> its path. signature: null for path + ".sig". */
    public static String sign(String path, String privateKey, String signature, String password) {
        return Native.text(Native.sign(Native.must(path), Native.must(privateKey), Native.utf8(signature), Native.utf8(password)));
    }
    /** The fingerprint of the key; an exception: the signature is not right. */
    public static String checkSignature(String path, String publicKey, String signature) { return Native.text(Native.checkSignature(Native.must(path), Native.must(publicKey), Native.utf8(signature))); }
    /** Signs a safe file with a block behind it, and with it what is not null. time: "now" or YYYY-MM-DDTHH:MM:SSZ. version: -1 for none -> the fingerprint of the key. */
    public static String signInside(String path, String privateKey, String password, String file, String time, long version) {
        return Native.text(Native.signInside(Native.must(path), Native.must(privateKey), Native.utf8(password), Native.utf8(file), Native.utf8(time), version));
    }
    public static void signRemove(String path) { Native.signRemove(Native.must(path)); }
    /** Encrypts a file with 32 secret bytes. That hides it; who made it is what a signature says. */
    public static void seal(String path, String out, byte[] secret) { Native.seal(Native.must(path), Native.must(out), secret, false); }
    public static void unseal(String path, String out, byte[] secret) { Native.seal(Native.must(path), Native.must(out), secret, true); }

    public static String version() { return Native.text(Native.version()); }
    /** The bits W5_CAP_ of vcol.h. */
    public static long capabilities() { return Native.capabilities(); }
    /** The name of a format in Column.formats, such as "png". */
    public static String formatName(int id) { return Native.text(Native.formatName(id & 255)); }

    public static boolean isDatabase(String path) { return Native.isDatabase(Native.must(path)); }
    /** The path under which Table.open and all functions on files find a table of a file with several: a plain file (database "main") or a database file. Vcol.write makes one that a plain file does not have yet. */
    public static String tableAddress(String path, String database, String table) { return Native.text(Native.tableAddress(Native.must(path), Native.must(database), Native.must(table))); }
    /** A dump into a database file, all of it or nothing -> a report as JSON. options: JSON as in db.h, such as {"kind":"mysql"}, or null. */
    public static String importDump(String dump, String path, String options) { return Native.text(Native.convert(true, Native.must(dump), Native.must(path), Native.utf8(options))); }
    public static String exportDump(String path, String dump, String options) { return Native.text(Native.convert(false, Native.must(path), Native.must(dump), Native.utf8(options))); }
    /** One state of the whole file, while others go on. */
    public static void backup(String path, String target) { Native.backup(Native.must(path), Native.must(target)); }
}
