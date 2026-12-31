package vcol;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * An open .vcol file, or a table of a database file (Vcol.tableAddress). Several threads may use it; their calls take turns, so a thread that wants to read at the same time
 * opens a Table of its own. Close it: the collector does not.
 */
public final class Table implements AutoCloseable {
    /** A column as the file has it. */
    public record Info(String name, String type, int dtype, long group, long segments, long width, long nulls, boolean hashDirectory, boolean timeTree) { }
    public record Stats(long fileBytes, long logicalBytes, long rows, long fecBytes, long columns, long segments, long groups, boolean container, boolean fec) { }

    /** What a file from anyone must have. keys: files with public keys, one of which must have signed it; file: the name signed inside; minVersion: the lowest signed version;
     *  secret: 32 bytes with which it is encrypted; parts: a file with hashes is not read whole, every group of rows is checked when it is read; noNaN: no NaN. null and 0: not asked.
     *  seal: what is asked of its seal, or null. */
    public record SafeOptions(List<String> keys, String file, long minVersion, byte[] secret, boolean parts, boolean noNaN, SealOptions seal) {
        public SafeOptions(List<String> keys, String file, long minVersion, byte[] secret, boolean parts, boolean noNaN) { this(keys, file, minVersion, secret, parts, noNaN, null); }
        public SafeOptions() { this(null, null, 0, null, false, false); }
        public SafeOptions(List<String> keys) { this(keys, null, 0, null, false, false); }
    }

    /** The seal of a file (vcol seal). keys: files NAME.pub or NAME.key, one of which must have sealed it, and which open what is hidden or encrypted for them; password: that of the seal, or of the
     *  private keys; set: the lookup file (*.ptn.lku) of the sealed set that the file belongs to; need: a file without a seal is refused; min: the lowest number of a seal; trust: whoever sealed it is
     *  trusted with what is in it. Then other files than safe ones are taken too, tables with changes, of a database, of an archive: Rust compares every byte with the seal, C decodes it. */
    public record SealOptions(List<String> keys, String password, String set, boolean need, long min, boolean trust) {
        public SealOptions(List<String> keys) { this(keys, null, null, true, 0, false); }
        public SealOptions(String password) { this(null, password, null, true, 0, false); }
    }

    private long handle;
    private boolean closed;
    private int uses;                                                       // scans and values that read from it
    private final long rows, version;
    private final List<Info> schema;
    private final Map<String, Integer> places = new LinkedHashMap<>();
    private String signedBy, sealedBy;
    private Map<String, String> signed = Map.of();

    private Table(long handle) {
        this.handle = handle;
        try {
            Object[] i = Native.tableInfo(handle);
            long[] head = (long[]) i[0];
            rows = head[0]; version = head[1];
            List<Info> l = new ArrayList<>();
            for (int k = 1; k + 2 < i.length; k += 3) {
                long[] x = (long[]) i[k + 2];
                Info c = new Info(Native.text((byte[]) i[k]), Native.text((byte[]) i[k + 1]), (int) x[0], x[1], x[2], x[3], x[4], x[5] != 0, x[6] != 0);
                places.putIfAbsent(c.name(), l.size());
                l.add(c);
            }
            schema = Collections.unmodifiableList(l);
        } catch (Throwable e) { Native.tableClose(handle); throw e; }
    }

    public static Table open(String path) { return open(path, 0); }

    /** The table as it was right before change `version`, 0: as it is now. */
    public static Table open(String path, long version) { return new Table(Native.open(Native.must(path), version)); }

    /**
     * Compressed tables, tables with old versions, documents: openSafe refuses them unless the program vcol of the same version is named here. It unpacks them in a process of its own that
     * can do nothing but send bytes back (Linux), and what comes back is checked like any other file. null: the one that VCOL_BOX in the environment names, or none.
     */
    public static void boxProgram(String path) { Native.boxProgram(Native.utf8(path)); }

    /** A file from anyone, written with WriteOptions.safe: every byte and value is checked before the first one is used. */
    public static Table openSafe(String path, SafeOptions o) {
        Object[] found = new Object[3];
        SealOptions s = o.seal == null ? new SealOptions(null, null, null, false, 0, false) : o.seal;
        String[] keys = o.keys == null ? null : o.keys.toArray(new String[0]);
        Table t = new Table(Native.openSafe(Native.must(path), Native.utf8(keys), Native.utf8(o.file), o.minVersion, o.secret, (o.parts ? 1 : 0) | (o.noNaN ? 2 : 0) | (s.need ? 4 : 0) | (s.trust ? 8 : 0),
            Native.utf8(s.keys == null ? null : s.keys.toArray(new String[0])), Native.utf8(s.password), Native.utf8(s.set), s.min, found));
        String by = Native.text((byte[]) found[2]);
        t.sealedBy = by == null || by.isEmpty() ? null : by;
        String key = Native.text((byte[]) found[0]);
        t.signedBy = key == null || key.isEmpty() ? null : key;
        Map<String, String> m = new LinkedHashMap<>();
        for (String line : Native.text((byte[]) found[1]).split("\n")) { int k = line.indexOf('='); if (k >= 0) m.put(line.substring(0, k), line.substring(k + 1)); }
        t.signed = Collections.unmodifiableMap(m);
        return t;
    }

    /** An encrypted file of our own; nothing decrypted goes to the disk. For files from others: openSafe. */
    public static Table openSealed(String path, byte[] secret) { return new Table(Native.openSealed(Native.must(path), secret)); }

    public long rows() { return rows; }
    /** The version this handle shows, 0: now. */
    public long version() { return version; }
    public List<Info> schema() { return schema; }
    public List<String> names() { return schema.stream().map(Info::name).toList(); }
    /** openSafe: the fingerprint of the key that signed, or null. */
    public String signedBy() { return signedBy; }
    /** openSafe: the fingerprint of the key that has sealed it, "password", or null. */
    public String sealedBy() { return sealedBy; }
    /** openSafe: what was signed with it. */
    public Map<String, String> signed() { return signed; }

    /** What a struct, enum, bytes, complex numbers or fractions consist of, as JSON; null: another type. */
    public synchronized String form(String column) { return Native.text(Native.tableForm(handle(), columnIndex(column))); }

    /** Also of a part: "place.x", "z.re", "price.num". Such a number is not below names().size(). */
    public int columnIndex(String column) {
        synchronized (this) {
            Integer k = places.get(column);
            if (k == null) places.put(column, k = Native.tableColumn(handle(), Native.must(column)));
            return k;
        }
    }

    int[] columns(String... names) {                                        // none: all
        int[] c = new int[names == null || names.length == 0 ? schema.size() : names.length];
        for (int k = 0; k < c.length; k++) c[k] = names == null || names.length == 0 ? k : columnIndex(names[k]);
        return c;
    }

    long handle() {                                                         // the caller holds the lock of this table
        if (closed) throw new IllegalStateException("the table is closed");
        return handle;
    }

    long handleOfUse() { return handle; }                                   // for scans, which go on after close

    /** All rows; no names: all columns. */
    public Map<String, Column> read(String... columns) { return read(0, rows, columns); }
    public Map<String, Column> read(long start, long count, String... columns) { return readRanges(new long[] {start, count}, 0, columns); }

    /** ranges: start, count, start, count .. threads 0: as many as useful. */
    public synchronized Map<String, Column> readRanges(long[] ranges, int threads, String... columns) {
        if (ranges.length % 2 != 0) throw VcolException.argument("ranges are pairs of start and count");
        return Column.named(Native.tableRead(handle(), columns(columns), ranges, threads));
    }

    /** Single rows, in the order given. */
    public synchronized Map<String, Column> take(long[] rows, String... columns) { return Column.named(Native.tableTake(handle(), columns(columns), rows)); }

    public long[] find(String column, Object value) { return find(column, value, value); }
    /** The rows whose value is from low to high. */
    public synchronized long[] find(String column, Object low, Object high) { return Native.tableFind(handle(), columnIndex(column), null, Filter.value(low), Filter.value(high)); }
    /** The same for a path in a column of documents, such as "orders[].sku". */
    public synchronized long[] findInDocuments(String column, String path, Object low, Object high) {
        return Native.tableFind(handle(), columnIndex(column), Native.must(path), Filter.value(low), Filter.value(high));
    }

    /** The rows of every key, in one pass over the column. */
    public synchronized long[][] findMany(String column, Column keys) {
        Object[] r = Native.tableFindMany(handle(), columnIndex(column), (Object[]) Column.raw(keys)[0]);
        long[] rows = (long[]) r[0], at = (long[]) r[1];
        long[][] each = new long[at.length - 1][];
        for (int k = 0; k < each.length; k++) each[k] = java.util.Arrays.copyOfRange(rows, (int) at[k], (int) at[k + 1]);
        return each;
    }

    /** The rows that pass every test. */
    public long[] filter(Filter... tests) { return filter(false, tests); }
    /** any: one test is enough. */
    public synchronized long[] filter(boolean any, Filter... tests) { return Native.tableFilter(handle(), Filter.raw(this, tests), any); }

    /** Ids of rows: given once and kept while the row lives. */
    public synchronized long[] rowIds(long start, long count) { return Native.tableRowIds(handle(), start, count); }
    /** One field of one document as JSON; null: it is not there. */
    public synchronized String field(String column, long row, String path) { return Native.text(Native.tableField(handle(), columnIndex(column), row, Native.must(path))); }
    /** The paths of a column of documents with the types of their values, as JSON. */
    public synchronized String fields(String column) { return Native.text(Native.tableFields(handle(), columnIndex(column))); }

    public synchronized Stats stats() {
        long[] s = Native.tableStats(handle());
        return new Stats(s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7] != 0, s[8] != 0);
    }

    /** Checks every hash and reads every column whole; an exception says what is wrong. */
    public synchronized void verify() { Native.tableVerify(handle()); }

    public void toCsv(String path, String... columns) { dump(path, false, null, -1, false, false, columns); }
    public void toJsonLines(String path, String... columns) { dump(path, true, null, -1, false, false, columns); }
    /** rows: null for all; limit -1: none; escape: a text that a spreadsheet would run as a formula gets a ' in front. */
    public synchronized void dump(String path, boolean jsonLines, long[] rows, long limit, boolean rowId, boolean escape, String... columns) {
        Native.tableDump(handle(), Native.must(path), Native.utf8(columns), rows, limit, (jsonLines ? 1 : 0) | (rowId ? 2 : 0) | (escape ? 4 : 0));
    }

    public Scan scan(String... columns) { return scan(new Scan.Options(), columns); }
    public synchronized Scan scan(Scan.Options o, String... columns) {
        int[] c = columns(columns);
        long h = Native.scanOpen(handle(), c, new long[] {o.start, o.count, o.batchRows, o.batchBytes, o.threads}, Filter.raw(this, o.tests), o.any);
        uses++;
        return new Scan(this, h, c);
    }

    /** One text, document or file in pieces; null: it is a null. */
    public synchronized Value openValue(String column, long row) {
        long[] size = new long[1];
        long h = Native.valueOpen(handle(), columnIndex(column), row, size);
        if (h == 0) return null;
        uses++;
        return new Value(this, h, size[0]);
    }

    synchronized void used() { if (--uses == 0 && closed) free(); }
    private void free() { long h = handle; handle = 0; if (h != 0) Native.tableClose(h); }

    /** Closes the file as soon as no scan and no value reads from it. */
    @Override public synchronized void close() { closed = true; if (uses == 0) free(); }
}
