package vcol;

import java.util.Arrays;

/** How a table is written or changed. What is not set is as the library has it. Every method gives this object back. */
public final class WriteOptions {
    /* the places of JP_W_ in javaport.h */
    private final long[] n = new long[21];
    private String clusterBy, scope, label, permissions;
    private String[] hashDirectory;

    public WriteOptions() { Arrays.fill(n, Long.MIN_VALUE); }

    private WriteOptions set(int k, long x) { n[k] = x; return this; }
    private WriteOptions set(int k, boolean x) { return set(k, x ? 1 : 0); }

    /** Of zstd; below 0: nothing is compressed. */
    public WriteOptions level(int x) { return set(0, x); }
    /** 0, 1: smaller, 2: as small as possible. */
    public WriteOptions optimize(int x) { return set(1, x); }
    /** MB/s that reading should reach. */
    public WriteOptions readSpeed(long x) { return set(2, x); }
    /** Time for the search of the smallest file. */
    public WriteOptions budget(java.time.Duration x) { return set(3, x.toMillis()); }
    public WriteOptions chunkBytes(long x) { return set(4, x); }
    public WriteOptions partitionRows(long x) { return set(5, x); }
    public WriteOptions threads(int x) { return set(6, x); }
    public WriteOptions vocabulary(int x) { return set(7, x); }
    public WriteOptions filters(boolean x) { return set(8, x); }
    /** 0 to 50 percent of redundancy for repairs. */
    public WriteOptions fecPercent(int x) { return set(9, x); }
    /** Changes that may wait before one folds them in. */
    public WriteOptions maxChanges(int x) { return set(10, x); }
    /** A file for Table.openSafe. */
    public WriteOptions safe(boolean x) { return set(11, x); }
    /** With safe, so that parts can be checked alone. */
    public WriteOptions hashes(boolean x) { return set(12, x); }
    /** Keeps a version of the table as it was before. */
    public WriteOptions versioned(boolean x) { return set(13, x); }
    /** Old values that no version keeps: they can never be read. Their bytes: false: gone when the call returns; true or not given: gone when the file was left alone for a while or the program ends. */
    public WriteOptions purgeLater(boolean x) { return set(14, x); }
    /** With clusterBy: the order in which the rows were given is not stored, so the file is smaller and that order is gone. */
    public WriteOptions forgetOrder(boolean x) { return set(15, x); }
    /** Intel QAT finds the repetitions for zstd (levels 1 to 12); the write fails where there is no such device. */
    public WriteOptions qat(boolean x) { return set(16, x); }
    /** For so many days what a change deletes or replaces can be got back: a version that ends by itself. */
    public WriteOptions keepDays(int x) { return set(17, Math.max(x, 0)); }
    /** New rows may bring names behind those an enum has. */
    public WriteOptions newNames(boolean x) { return set(18, x); }
    /** false: a new file never keeps versions of its own. */
    public WriteOptions versionsInside(boolean x) { return set(19, x); }
    /** JPEG files in columns of images are stored a fifth smaller and come back byte for byte, but reading takes longer. */
    public WriteOptions lepton(boolean x) { return set(20, x); }
    /** What may be done with a new file: a name such as "readonly" or "append-only", or letters of rwacduvp. */
    public WriteOptions permissions(String x) { permissions = x; return this; }
    /** Sorts the rows by this column. */
    public WriteOptions clusterBy(String column) { clusterBy = column; return this; }
    /** Columns that get a directory for fast finding of equal values. */
    public WriteOptions hashDirectory(String... columns) { hashDirectory = columns; return this; }
    /** A scope saved in the file: which of the touched cells the version keeps. */
    public WriteOptions scope(String name) { scope = name; return this; }
    /** A text stored with the version. */
    public WriteOptions label(String text) { label = text; return this; }

    static Object[] raw(WriteOptions o) {
        return o == null ? null : new Object[] {o.n, Native.utf8(o.clusterBy), Native.utf8(o.scope), Native.utf8(o.label), Native.utf8(o.hashDirectory), Native.utf8(o.permissions)};
    }
}
