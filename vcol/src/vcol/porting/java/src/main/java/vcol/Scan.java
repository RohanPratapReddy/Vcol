package vcol;

import java.util.Iterator;
import java.util.Map;
import java.util.NoSuchElementException;

/** A table read in batches: for (Scan.Batch b : scan) .. */
public final class Scan implements AutoCloseable, Iterable<Scan.Batch> {
    /** rows: the numbers of the rows in the table. */
    public record Batch(Map<String, Column> columns, long[] rows) { }

    /** Every method gives this object back. */
    public static final class Options {
        long start, count, batchRows, batchBytes;
        int threads;
        boolean any;
        Filter[] tests = {};
        /** count 0: to the last row. */
        public Options range(long start, long count) { this.start = start; this.count = count; return this; }
        /** rows 0: 65536; bytes 0: no limit. */
        public Options batch(long rows, long bytes) { batchRows = rows; batchBytes = bytes; return this; }
        public Options threads(int n) { threads = n; return this; }
        public Options where(Filter... tests) { this.tests = tests; return this; }
        public Options whereAny(Filter... tests) { this.tests = tests; any = true; return this; }
    }

    final Table table;
    private final int[] columns;
    private long handle;

    Scan(Table table, long handle, int[] columns) { this.table = table; this.handle = handle; this.columns = columns; }

    long handle() { if (handle == 0) throw new IllegalStateException("the scan is closed"); return handle; }

    /** null after the last batch. */
    public Batch next() {
        synchronized (table) {
            Object[] b = Native.scanNext(handle(), table.handleOfUse(), columns);
            return b == null ? null : new Batch(Column.named((Object[]) b[1]), (long[]) b[0]);
        }
    }

    /** The next batch begins at this row, or at the next one that passes the tests. */
    public void seek(long row) { synchronized (table) { Native.scanSeek(handle(), row); } }

    @Override public Iterator<Batch> iterator() {
        return new Iterator<>() {
            private Batch ahead;
            private boolean end;
            @Override public boolean hasNext() { if (ahead == null && !end) end = (ahead = Scan.this.next()) == null; return ahead != null; }
            @Override public Batch next() { if (!hasNext()) throw new NoSuchElementException(); Batch b = ahead; ahead = null; return b; }
        };
    }

    @Override public void close() {
        synchronized (table) {
            if (handle == 0) return;
            Native.scanClose(handle);
            handle = 0;
            table.used();
        }
    }
}
