package vcol;

import java.io.IOException;
import java.io.InputStream;

/** Writes rows in batches of any size. End it with finish; close without it drops the rows that are not written yet, and a new table does not appear. */
public final class Writer implements AutoCloseable {
    /** In the order of vcol.h. */
    public enum Mode { NEW, APPEND, UPSERT, UPDATE, DELETE }
    /** version: the last one made, 0: none. */
    public record Done(long rows, long version) { }

    private long handle;

    private Writer(long handle) { this.handle = handle; }

    public static Writer open(String path) { return open(path, Mode.NEW, null, 0, 0, null); }
    public static Writer open(String path, Mode mode, WriteOptions options) { return open(path, mode, null, 0, 0, options); }
    /** key: the key column of UPSERT. batchRows 0: 2^20; batchBytes 0: 64 MiB. */
    public static Writer open(String path, Mode mode, String key, long batchRows, long batchBytes, WriteOptions options) {
        return new Writer(Native.writerOpen(Native.must(path), mode.ordinal(), Native.utf8(key), batchRows, batchBytes, WriteOptions.raw(options)));
    }

    private long handle() { if (handle == 0) throw new IllegalStateException("the writer has ended"); return handle; }

    public synchronized void write(Column... columns) { Native.writerPush(handle(), null, Column.raw(columns), false); }
    /** Mode.UPDATE: new values for rows by number. */
    public synchronized void update(long[] rows, Column... columns) { Native.writerPush(handle(), rows, Column.raw(columns), false); }
    /** Mode.DELETE: the rows go at finish, together. */
    public synchronized void delete(long... rows) { Native.writerPush(handle(), rows, null, false); }

    /** One row whose value in `column` comes from a stream. row: its number for Mode.UPDATE, else -1. After an exception only close is left. */
    public synchronized void writeFrom(long row, String column, InputStream source, Column... columns) throws IOException {
        int k = 0;
        while (k < columns.length && !columns[k].name().equals(column)) k++;
        if (k == columns.length) throw VcolException.argument("no column '" + column + "'");
        Native.writerPush(handle(), row < 0 ? null : new long[] {row}, Column.raw(columns), true);
        byte[] b = new byte[1 << 18];
        for (int n; (n = source.read(b)) >= 0; ) if (n > 0) Native.writerMore(handle, k, b, n);
        Native.writerEnd(handle);
    }

    /** All that is left of a scan. */
    public synchronized void writeScan(Scan scan) { synchronized (scan.table) { Native.writerScan(handle(), scan.handle()); } }
    public synchronized void flush() { Native.writerFlush(handle()); }

    /** Writes the rest; a new table appears now. */
    public synchronized Done finish() {
        long h = handle();
        handle = 0;                                                         // it is gone also after an error
        long[] x = Native.writerFinish(h);
        return new Done(x[0], x[1]);
    }

    @Override public synchronized void close() { long h = handle; handle = 0; if (h != 0) Native.writerAbort(h); }
}
