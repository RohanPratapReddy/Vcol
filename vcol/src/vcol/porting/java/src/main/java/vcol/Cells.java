package vcol;

import java.math.BigDecimal;
import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.time.Instant;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.util.ArrayList;
import java.util.List;

/** Parameters and answers of databases in one piece of bytes (vdb_pack_result in db.h): numbers from the low byte up; a cell is its type and its value. */
final class Cells {
    private static final int NULL = 0, BOOL = 1, INT = 2, FLOAT = 3, DECIMAL = 4, DATE = 5, TEXT = 6, BYTES = 7, JSON = 8;

    private ByteBuffer b;

    private Cells(ByteBuffer b) { this.b = b.order(ByteOrder.LITTLE_ENDIAN); }

    private ByteBuffer room(int n) {
        if (b.remaining() < n) {
            ByteBuffer c = ByteBuffer.allocate(Math.toIntExact(Math.max(Math.min(b.capacity() * 2L, Integer.MAX_VALUE - 8), (long) b.position() + n))).order(ByteOrder.LITTLE_ENDIAN);
            b = c.put(b.flip());
        }
        return b;
    }
    private byte[] done() { return java.util.Arrays.copyOf(b.array(), b.position()); }

    /** The words of a Redis command: u32 length and bytes for each. */
    static byte[] words(Object... words) {
        Cells c = new Cells(ByteBuffer.allocate(256));
        for (Object w : words) {
            if (!(w instanceof byte[] || w instanceof CharSequence || w instanceof Number)) throw VcolException.argument("a word is a text, a number or bytes");
            byte[] x = w instanceof byte[] a ? a : w.toString().getBytes(StandardCharsets.UTF_8);
            c.room(4).putInt(x.length); c.room(x.length).put(x);
        }
        return c.done();
    }

    static byte[] pack(Object... params) {
        if (params == null || params.length == 0) return null;
        Cells c = new Cells(ByteBuffer.allocate(256));
        c.b.putInt(params.length);
        for (Object v : params) c.cell(v);
        return c.done();
    }
    private void piece(int type, Object v) {
        byte[] x = v instanceof byte[] a ? a : v.toString().getBytes(StandardCharsets.UTF_8);
        room(9).put((byte) type).putLong(x.length);
        room(x.length).put(x);
    }
    private void cell(Object v) {
        if (v == null) room(1).put((byte) NULL);
        else if (v instanceof Boolean x) room(2).put((byte) BOOL).put((byte) (x ? 1 : 0));
        else if (v instanceof Long || v instanceof Integer || v instanceof Short || v instanceof Byte) room(9).put((byte) INT).putLong(((Number) v).longValue());
        else if (v instanceof Double || v instanceof Float) room(9).put((byte) FLOAT).putDouble(((Number) v).doubleValue());
        else if (v instanceof BigDecimal x) piece(DECIMAL, x.toPlainString());
        else if (v instanceof BigInteger) piece(DECIMAL, v);
        else if (v instanceof byte[]) piece(BYTES, v);
        else if (v instanceof CharSequence || v instanceof Character) piece(TEXT, v);
        else if (v instanceof Database.SqlDate x) piece(DATE, x.text());
        else if (v instanceof Instant x) piece(DATE, x.toString().replace('T', ' ').replace("Z", ""));
        else if (v instanceof LocalDate) piece(DATE, v);
        else if (v instanceof LocalDateTime x) piece(DATE, x.toString().replace('T', ' '));
        else if (v instanceof Database.Document x) piece(JSON, x.json());
        else throw VcolException.argument("a parameter of type " + v.getClass().getName() + " is not possible: for a document there is Database.Document");
    }

    private byte[] take(long n) { byte[] x = new byte[Math.toIntExact(n)]; b.get(x); return x; }
    private String text(long n) { return new String(take(n), StandardCharsets.UTF_8); }
    private Object value() {
        int t = b.get();
        switch (t) {
            case NULL: return null;
            case BOOL: return b.get() != 0;
            case INT: return b.getLong();
            case FLOAT: return b.getDouble();
            case BYTES: return take(b.getLong());
            case DECIMAL: { String s = text(b.getLong()); try { return new BigDecimal(s); } catch (NumberFormatException e) { return s; } }      // NaN
            case DATE: return new Database.SqlDate(text(b.getLong()));
            case JSON: return new Database.Document(text(b.getLong()));
            default: return text(b.getLong());
        }
    }
    static Database.Result unpack(byte[] data) {
        Cells c = new Cells(ByteBuffer.wrap(data));
        int n = c.b.getInt();
        long rows = c.b.getLong(), changed = c.b.getLong(), last = c.b.getLong();
        String notice = c.text(c.b.getInt());
        List<String> names = new ArrayList<>(n);
        for (int k = 0; k < n; k++) names.add(c.text(c.b.getInt()));
        List<Object[]> list = new ArrayList<>();
        for (long left = c.b.getLong(); left > 0; left--) { Object[] r = new Object[n]; for (int k = 0; k < n; k++) r[k] = c.value(); list.add(r); }
        return new Database.Result(names, list, rows, changed, last, notice);
    }
}
