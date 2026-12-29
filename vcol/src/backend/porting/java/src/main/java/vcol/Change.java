package vcol;

/** One change for Vcol.apply. Row numbers are those of the table before the call. */
public final class Change {
    final Object[] raw;

    private Change(int op, String key, long[] rows, Column[] columns) { raw = new Object[] {new int[] {op}, Native.utf8(key), rows, Column.raw(columns)}; }

    public static Change append(Column... columns) { return new Change(1, null, null, columns); }
    public static Change update(long[] rows, Column... columns) { return new Change(2, null, rows, columns); }
    public static Change delete(long... rows) { return new Change(3, null, rows, null); }
    public static Change upsert(String key, Column... columns) { return new Change(4, key, null, columns); }
}
