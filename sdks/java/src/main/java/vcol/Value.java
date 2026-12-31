package vcol;

import java.io.InputStream;
import java.util.Objects;

/** One text, document or file as a stream. It may be larger than memory. */
public final class Value extends InputStream {
    private final Table table;
    private final long size;
    private long handle;

    Value(Table table, long handle, long size) { this.table = table; this.handle = handle; this.size = size; }

    public long size() { return size; }
    private long handle() { if (handle == 0) throw new IllegalStateException("the value is closed"); return handle; }
    public void seek(long at) { synchronized (table) { Native.valueSeek(handle(), at); } }

    @Override public int read() { byte[] b = new byte[1]; return read(b, 0, 1) < 0 ? -1 : b[0] & 255; }

    @Override public int read(byte[] to, int offset, int count) {
        Objects.checkFromIndexSize(offset, count, to.length);
        if (count == 0) return 0;
        synchronized (table) { int n = Native.valueRead(handle(), to, offset, count); return n == 0 ? -1 : n; }
    }

    @Override public void close() {
        synchronized (table) {
            if (handle == 0) return;
            Native.valueClose(handle);
            handle = 0;
            table.used();
        }
    }
}
