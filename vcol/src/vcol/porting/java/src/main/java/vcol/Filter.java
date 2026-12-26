package vcol;

import java.nio.charset.StandardCharsets;

/** One test of a filter or scan: a column against one value, or two (BETWEEN). Values are texts for the library, which reads them as the type of the column. */
public record Filter(String column, Op op, Object value, Object value2) {
    /** In the order of vcol.h. */
    public enum Op { EQ, NE, LT, LE, GT, GE, BETWEEN, IS_NULL, IS_NOT_NULL, PREFIX }

    public static Filter eq(String column, Object value) { return new Filter(column, Op.EQ, value, null); }
    public static Filter ne(String column, Object value) { return new Filter(column, Op.NE, value, null); }
    public static Filter lt(String column, Object value) { return new Filter(column, Op.LT, value, null); }
    public static Filter le(String column, Object value) { return new Filter(column, Op.LE, value, null); }
    public static Filter gt(String column, Object value) { return new Filter(column, Op.GT, value, null); }
    public static Filter ge(String column, Object value) { return new Filter(column, Op.GE, value, null); }
    public static Filter between(String column, Object low, Object high) { return new Filter(column, Op.BETWEEN, low, high); }
    public static Filter isNull(String column) { return new Filter(column, Op.IS_NULL, null, null); }
    public static Filter isNotNull(String column) { return new Filter(column, Op.IS_NOT_NULL, null, null); }
    public static Filter prefix(String column, String start) { return new Filter(column, Op.PREFIX, start, null); }

    static byte[] value(Object v) {
        if (v == null) return null;
        if (v instanceof byte[] b) return b;
        if (v instanceof java.math.BigDecimal d) return d.toPlainString().getBytes(StandardCharsets.UTF_8);
        String s = v.toString();
        if (v instanceof java.time.Instant) s = s.substring(0, s.length() - 1);      // without the Z
        return s.getBytes(StandardCharsets.UTF_8);
    }

    static Object[] raw(Table t, Filter... tests) {
        Object[] r = new Object[tests.length];
        for (int k = 0; k < r.length; k++) r[k] = new Object[] {new int[] {t.columnIndex(tests[k].column), tests[k].op.ordinal()}, value(tests[k].value), value(tests[k].value2)};
        return r;
    }
}
