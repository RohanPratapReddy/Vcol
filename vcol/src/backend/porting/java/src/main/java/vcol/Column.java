package vcol;

import java.lang.reflect.Array;
import java.math.BigDecimal;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.time.Instant;
import java.time.LocalDate;
import java.time.ZoneOffset;
import java.time.temporal.ChronoUnit;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * One column of a batch as flat arrays: what a table gives, and what is written. Values are made one by one when they are asked for. The arrays are not copied: whoever changes
 * them changes the column.
 */
public final class Column {
    /** In the order of javaport.h. */
    public enum Kind { NUMBER, DATETIME, DECIMAL, CHAR, LABELS, TEXT, JSON, YAML, TABLE, FILE, URL, EMAIL, PHONE, ARRAY, CLIPS, STRUCT, ENUM, COMPLEX, FRACTION, BYTES }

    /** What files and arrays hold, with the types of vcol.h. */
    public enum Media {
        IMAGE(0xE1), VIDEO(0xE2), AUDIO(0xE3), VECTOR(0xE4), MATRIX(0xE5), TENSOR(0xE6),
        /** Whole Vcol files, one in each row. */
        VCOL(0xF3);
        final int type;
        Media(int type) { this.type = type; }
    }

    /** One array of a column: its shape, and its values as an array of the type of the column. */
    public record ArrayValue(int[] shape, Object values) { }

    /** A complex number of floats. */
    public record Complex(double re, double im) { }

    /* the places of JP_COL_ and JP_M_ in javaport.h */
    private static final int NAME = 0, META = 1, VALUES = 2, DATA = 3, OFFSETS = 4, VALID = 5, SHAPES = 6, FORMATS = 7, VIDEO = 8, AUDIO = 9, KEY = 10, TYPES = 11, EXTRA = 12, SIZE = 13;
    private static final int M_KIND = 0, M_DTYPE = 1, M_ROWS = 2, M_ELEMENT = 3, M_WIDTH = 4, M_UNIT = 5, M_PLACES = 6, M_DIMS = 7, M_FIXED = 8, M_ORDERED = 9, M_MODE = 10, M_LOSSLESS = 11, M_SIZE = 12;
    private static final ChronoUnit[] UNITS = {ChronoUnit.YEARS, ChronoUnit.MONTHS, ChronoUnit.WEEKS, ChronoUnit.DAYS, ChronoUnit.HOURS, ChronoUnit.MINUTES, ChronoUnit.SECONDS, ChronoUnit.MILLIS,
        ChronoUnit.MICROS, ChronoUnit.NANOS};

    private final Object[] raw;
    private final int[] meta;
    private long[] places;                                                  // where the array of every row begins

    Column(Object[] raw) { this.raw = raw; this.meta = (int[]) raw[META]; }

    private Column(String name, Kind kind, int rows) {
        raw = new Object[SIZE];
        meta = new int[M_SIZE];
        raw[NAME] = Native.must(name); raw[META] = meta;
        meta[M_KIND] = kind.ordinal(); meta[M_ROWS] = rows;
    }

    static Object[] raw(Column... columns) {
        if (columns == null) return null;
        Object[] r = new Object[columns.length];
        for (int k = 0; k < r.length; k++) r[k] = columns[k].raw;
        return r;
    }

    static Map<String, Column> named(Object[] raws) {                       // one that is there twice counts once
        Map<String, Column> m = new LinkedHashMap<>();
        for (Object r : raws) { Column c = new Column((Object[]) r); m.put(c.name(), c); }
        return m;
    }

    /* ---- making columns */

    private static Column numbers(String name, Object values, char element, int width) {
        Column c = new Column(name, Kind.NUMBER, Array.getLength(values));
        c.raw[VALUES] = values; c.meta[M_ELEMENT] = element; c.meta[M_WIDTH] = width;
        return c;
    }

    public static Column of(String name, byte... values) { return numbers(name, values, 'i', 1); }
    public static Column of(String name, short... values) { return numbers(name, values, 'i', 2); }
    public static Column of(String name, int... values) { return numbers(name, values, 'i', 4); }
    public static Column of(String name, long... values) { return numbers(name, values, 'i', 8); }
    public static Column of(String name, float... values) { return numbers(name, values, 'f', 4); }
    public static Column of(String name, double... values) { return numbers(name, values, 'f', 8); }

    public static Column of(String name, boolean... values) {
        byte[] b = new byte[values.length];
        for (int r = 0; r < b.length; r++) b[r] = (byte) (values[r] ? 1 : 0);
        return numbers(name, b, 'b', 1);
    }

    /** The bits of a byte[], short[], int[] or long[] as numbers without a sign. */
    public static Column unsigned(String name, Object values) { return numbers(name, values, 'u', width(values)); }

    private static int width(Object values) {
        if (values instanceof byte[]) return 1;
        if (values instanceof short[]) return 2;
        if (values instanceof int[] || values instanceof float[]) return 4;
        if (values instanceof long[] || values instanceof double[]) return 8;
        throw VcolException.argument("an array of numbers is needed");
    }

    private static char element(Object values) { return values instanceof float[] || values instanceof double[] ? 'f' : 'i'; }

    private static Column pieces(String name, Kind kind, byte[][] parts) {
        Column c = new Column(name, kind, parts.length);
        long[] offsets = new long[parts.length + 1];
        byte[] valid = null;
        for (int r = 0; r < parts.length; r++) {
            if (parts[r] == null) valid = missing(valid, parts.length, r);
            offsets[r + 1] = offsets[r] + (parts[r] == null ? 0 : parts[r].length);
        }
        if (offsets[parts.length] > Integer.MAX_VALUE - 8) throw new VcolException(VcolException.Code.LIMIT, "too much for one array: write fewer rows at once");
        byte[] data = new byte[(int) offsets[parts.length]];
        for (int r = 0; r < parts.length; r++) if (parts[r] != null) System.arraycopy(parts[r], 0, data, (int) offsets[r], parts[r].length);
        c.raw[DATA] = data; c.raw[OFFSETS] = offsets; c.raw[VALID] = valid;
        return c;
    }

    private static byte[] missing(byte[] valid, int rows, int row) {
        if (valid == null) { valid = new byte[rows]; Arrays.fill(valid, (byte) 1); }
        valid[row] = 0;
        return valid;
    }

    private static Column strings(String name, Kind kind, List<String> values) {
        byte[][] parts = new byte[values.size()][];
        int r = 0;
        for (String s : values) parts[r++] = Native.utf8(s);
        return pieces(name, kind, parts);
    }

    /** null is a null, here and in every list below. */
    public static Column text(String name, List<String> values) { return strings(name, Kind.TEXT, values); }
    public static Column text(String name, String... values) { return strings(name, Kind.TEXT, Arrays.asList(values)); }
    /** Documents as JSON. How they are kept: withMode. */
    public static Column json(String name, List<String> values) { return strings(name, Kind.JSON, values); }
    public static Column yaml(String name, List<String> values, boolean lossless) { Column c = strings(name, Kind.YAML, values); c.meta[M_LOSSLESS] = lossless ? 1 : 0; return c; }
    /** Small tables, each as a JSON list of objects. */
    public static Column table(String name, List<String> values) { return strings(name, Kind.TABLE, values); }
    public static Column url(String name, List<String> values) { return strings(name, Kind.URL, values); }
    public static Column email(String name, List<String> values) { return strings(name, Kind.EMAIL, values); }
    public static Column phone(String name, List<String> values) { return strings(name, Kind.PHONE, values); }

    /** Whole files. media: IMAGE, VIDEO, AUDIO or VCOL. */
    public static Column files(String name, Media media, List<byte[]> values) {
        Column c = pieces(name, Kind.FILE, values.toArray(new byte[0][]));
        c.meta[M_DTYPE] = media.type;
        return c;
    }

    /** Texts that are flat already: value r is data[offsets[r] .. offsets[r + 1]), and offsets[0] is 0. */
    public static Column flat(String name, Kind kind, byte[] data, long[] offsets) {
        if (kind.compareTo(Kind.TEXT) < 0 || kind.compareTo(Kind.PHONE) > 0) throw VcolException.argument("a column of kind " + kind + " has no bytes");
        if (offsets.length == 0) throw VcolException.argument("offsets begin with 0");
        Column c = new Column(name, kind, offsets.length - 1);
        c.raw[DATA] = data; c.raw[OFFSETS] = offsets;
        return c;
    }

    /** Dates as numbers of units since 1970, Long.MIN_VALUE: none. */
    public static Column datetimes(String name, ChronoUnit unit, long... values) {
        int u = Arrays.asList(UNITS).indexOf(unit);
        if (u < 0) throw VcolException.argument("unknown unit " + unit);
        Column c = new Column(name, Kind.DATETIME, values.length);
        c.raw[VALUES] = values; c.meta[M_ELEMENT] = 'i'; c.meta[M_WIDTH] = 8; c.meta[M_UNIT] = u;
        return c;
    }

    /** unit: SECONDS or finer. What is finer than the unit is cut off. */
    public static Column instants(String name, ChronoUnit unit, List<Instant> values) {
        long[] v = new long[values.size()];
        int r = 0;
        for (Instant i : values) v[r++] = i == null ? Long.MIN_VALUE : switch (unit) {
            case SECONDS -> i.getEpochSecond();
            case MILLIS -> i.toEpochMilli();
            case MICROS -> Math.addExact(Math.multiplyExact(i.getEpochSecond(), 1_000_000L), i.getNano() / 1000);
            case NANOS -> Math.addExact(Math.multiplyExact(i.getEpochSecond(), 1_000_000_000L), i.getNano());
            default -> throw VcolException.argument("instants need SECONDS, MILLIS, MICROS or NANOS");
        };
        return datetimes(name, unit, v);
    }

    public static Column dates(String name, List<LocalDate> values) {
        long[] v = new long[values.size()];
        int r = 0;
        for (LocalDate d : values) v[r++] = d == null ? Long.MIN_VALUE : d.toEpochDay();
        return datetimes(name, ChronoUnit.DAYS, v);
    }

    /** Numbers without their point: 1250 with 2 places is 12.50. */
    public static Column decimals(String name, int places, long... values) {
        Column c = new Column(name, Kind.DECIMAL, values.length);
        c.raw[VALUES] = values; c.meta[M_ELEMENT] = 'i'; c.meta[M_WIDTH] = 8; c.meta[M_PLACES] = places;
        return c;
    }

    /** A number with more places than `places` is an ArithmeticException: nothing is rounded. */
    public static Column decimals(String name, int places, List<BigDecimal> values) {
        long[] v = new long[values.size()];
        byte[] valid = null;
        int r = 0;
        for (BigDecimal d : values) {
            if (d == null) valid = missing(valid, v.length, r); else v[r] = d.setScale(places).unscaledValue().longValueExact();
            r++;
        }
        Column c = decimals(name, places, v);
        c.raw[VALID] = valid;
        return c;
    }

    /** One Unicode character for each row. */
    public static Column chars(String name, int... codePoints) {
        Column c = new Column(name, Kind.CHAR, codePoints.length);
        c.raw[VALUES] = codePoints; c.meta[M_ELEMENT] = 'u'; c.meta[M_WIDTH] = 4;
        return c;
    }

    /** codes: numbers of levels. ordered: the levels are given from the lowest to the highest. */
    public static Column labels(String name, int[] codes, List<String> levels, boolean ordered) {
        Column l = strings(name, Kind.LABELS, levels);
        if (l.raw[VALID] != null) throw VcolException.argument("a level is null");
        l.meta[M_ROWS] = codes.length; l.meta[M_ELEMENT] = 'u'; l.meta[M_WIDTH] = 4; l.meta[M_ORDERED] = ordered ? 1 : 0;
        l.raw[VALUES] = codes;
        return l;
    }

    /** The levels in the order in which they come. */
    public static Column labels(String name, List<String> values) {
        Map<String, Integer> seen = new LinkedHashMap<>();
        int[] codes = new int[values.size()];
        byte[] valid = null;
        int r = 0;
        for (String s : values) {
            if (s == null) valid = missing(valid, codes.length, r);
            else { Integer k = seen.get(s); if (k == null) { k = seen.size(); seen.put(s, k); } codes[r] = k; }
            r++;
        }
        Column c = labels(name, codes, List.copyOf(seen.keySet()), false);
        c.raw[VALID] = valid;
        return c;
    }

    /** Arrays of one shape back to back. Rows that are null keep their place. */
    public static Column arrays(String name, Media media, Object values, int... shape) {
        long size = 1;
        for (int d : shape) size *= d;
        int rows = size > 0 ? (int) (Array.getLength(values) / size) : 0;
        return arrays(name, media, values, shape, shape.length, true, rows);
    }

    /** Arrays of different shapes back to back; shapes: `dimensions` numbers for each row. Rows that are null have zeros there and no values. */
    public static Column arrays(String name, Media media, Object values, int[] shapes, int dimensions) {
        if (dimensions < 1) throw VcolException.argument("arrays have 1 to 8 dimensions");
        return arrays(name, media, values, shapes, dimensions, false, shapes.length / dimensions);
    }

    private static Column arrays(String name, Media media, Object values, int[] shapes, int dimensions, boolean fixed, int rows) {
        Column c = new Column(name, Kind.ARRAY, rows);
        c.raw[VALUES] = values; c.raw[SHAPES] = shapes;
        c.meta[M_DTYPE] = media.type; c.meta[M_ELEMENT] = element(values); c.meta[M_WIDTH] = width(values); c.meta[M_DIMS] = dimensions; c.meta[M_FIXED] = fixed ? 1 : 0;
        return c;
    }

    /* ---- types with parts. What they consist of is a form in JSON, as Table.form gives it */

    private static Object plain(Object v) {                                 // for Json.write
        if (v instanceof byte[] b) return Base64.getEncoder().encodeToString(b);
        if (v instanceof Instant i) { String s = i.toString(); return s.substring(0, s.length() - 1); }
        if ((v instanceof Double || v instanceof Float) && !Double.isFinite(((Number) v).doubleValue())) return v.toString();
        if (v instanceof Complex c) return Map.of("re", plain(c.re()), "im", plain(c.im()));
        if (v instanceof Map<?, ?> m) { Map<String, Object> o = new LinkedHashMap<>(); m.forEach((k, x) -> o.put(String.valueOf(k), plain(x))); return o; }
        if (v instanceof Iterable<?> l) { List<Object> o = new ArrayList<>(); for (Object x : l) o.add(plain(x)); return o; }
        return v;
    }
    private static List<String> texts(Iterable<?> values) { List<String> l = new ArrayList<>(); for (Object x : values) l.add(x == null ? null : Json.write(plain(x))); return l; }

    /** kind: STRUCT, ENUM, COMPLEX or FRACTION; every value is JSON. form: such as {"fields":{"x":"f8","y":"f8"},"called":"Point"}, {"names":["open","paid"]}, {"of":"f8","shape":[2,2]}. */
    public static Column formed(String name, Kind kind, String form, List<String> json) {
        if (kind != Kind.STRUCT && kind != Kind.ENUM && kind != Kind.COMPLEX && kind != Kind.FRACTION) throw VcolException.argument("a column of kind " + kind + " has no parts");
        Column c = strings(name, kind, json);
        c.raw[TYPES] = Native.utf8(form);
        return c;
    }
    /** fields: names with types, in this order: "f8" (8 bytes), "i4", "text", "bool", "date", .., or a Map such as {"type": "decimal", "places": 2}. */
    public static Column structs(String name, Map<String, ?> fields, List<? extends Map<String, ?>> values) {
        return formed(name, Kind.STRUCT, Json.write(Map.of("fields", fields)), texts(values));
    }
    /** Only these names may be there, also later (but with WriteOptions.newNames). */
    public static Column enums(String name, List<String> names, List<String> values) { return formed(name, Kind.ENUM, Json.write(Map.of("names", names)), texts(values)); }
    /** re, im, re, im .. */
    public static Column complex(String name, double... pairs) { return complexOf(name, pairs, pairs.length, 8); }
    public static Column complex(String name, float... pairs) { return complexOf(name, pairs, pairs.length, 4); }
    private static Column complexOf(String name, Object pairs, int n, int width) {
        if (n % 2 != 0) throw VcolException.argument("complex numbers are re, im, re, im ..");
        Column c = new Column(name, Kind.COMPLEX, n / 2);
        c.raw[VALUES] = pairs; c.meta[M_ELEMENT] = 'f'; c.meta[M_WIDTH] = width;
        return c;
    }
    /** Exact: "1/3", "-5". Up to 64 bits above and below the line. */
    public static Column fractions(String name, List<String> values) { return formed(name, Kind.FRACTION, "{\"of\":\"u8\"}", texts(values)); }
    /** Any bytes. size: every row has as many; 0: any number. */
    public static Column bytes(String name, int size, List<byte[]> values) {
        Column c = pieces(name, Kind.BYTES, values.toArray(new byte[0][]));
        if (size > 0) c.raw[TYPES] = Native.utf8("{\"size\":" + size + "}");
        return c;
    }

    /** Video and sound together, two columns of arrays. */
    public static Column clips(String name, Column video, Column audio) {
        if (video.kind() != Kind.ARRAY || audio.kind() != Kind.ARRAY) throw VcolException.argument("clips are made of two columns of arrays");
        Column c = new Column(name, Kind.CLIPS, video.rows());
        c.raw[VIDEO] = video.raw; c.raw[AUDIO] = audio.raw;
        return c;
    }

    private Column copy() { Object[] r = raw.clone(); r[META] = meta.clone(); return new Column(r); }

    public Column withName(String name) { Column c = copy(); c.raw[NAME] = Native.must(name); return c; }

    /** Which rows are not null. */
    public Column withValid(boolean... valid) {
        Column c = copy();
        byte[] b = new byte[valid.length];
        for (int r = 0; r < b.length; r++) b[r] = (byte) (valid[r] ? 1 : 0);
        c.raw[VALID] = b;
        return c;
    }

    /** The numbers of an array column have no sign (photos, for example), or are floats of 16 bits in a short[]. */
    public Column withElement(char element) {
        if (element != 'i' && element != 'u' && element != 'f') throw VcolException.argument("i, u or f");
        Column c = copy(); c.meta[M_ELEMENT] = element; return c;
    }

    private Column extra(int k, double x) {                                 // the places of JP_X_
        Column c = copy();
        double[] e = {Double.NaN, Double.NaN, Double.NaN, Double.NaN};
        if (raw[EXTRA] != null) e = ((double[]) raw[EXTRA]).clone();
        e[k] = x;
        c.raw[EXTRA] = e;
        return c;
    }
    /** Arrays may be kept with this error at most (root of the mean square), which makes them smaller. */
    public Column withMaxRmse(double x) { return extra(0, x); }
    /** Arrays: patches whose values differ by at most this much on average are stored as one, which changes values; 0 or more. */
    public Column withSimilarity(double x) { return extra(1, x); }
    /** Clips: frames and samples for each second. */
    public Column withRates(double framesPerSecond, double sampleRate) { return extra(2, framesPerSecond).extra(3, sampleRate); }

    /** Documents. 0: as text, 1: a column for each path, 2: found by `key`. */
    public Column withMode(int mode, String key) { Column c = copy(); c.meta[M_MODE] = mode; c.raw[KEY] = Native.utf8(key); return c; }

    /** Structs, enums, bytes, complex numbers, fractions: what they consist of, as JSON; null: it is not known. */
    public String form() { return kind().compareTo(Kind.STRUCT) < 0 ? null : Native.text((byte[]) raw[TYPES]); }
    /** Documents and tables: types of paths, as JSON. */
    public Column withTypes(String json) { Column c = copy(); c.raw[TYPES] = Native.utf8(json); return c; }

    /* ---- reading */

    public String name() { return Native.text((byte[]) raw[NAME]); }
    public Kind kind() { return Kind.values()[meta[M_KIND]]; }
    public int rows() { return meta[M_ROWS]; }
    /** The type in the file, see Table.Info. */
    public int dtype() { return meta[M_DTYPE]; }
    /** 'i', 'u', 'f' or 'b' (0 and 1 in a byte[]). */
    public char element() { return (char) meta[M_ELEMENT]; }
    /** Numbers, dates, decimals without the point, code points, numbers of labels, or the elements of all arrays back to back; null for the other kinds. */
    public Object values() { return raw[VALUES]; }
    public byte[] data() { return (byte[]) raw[DATA]; }
    public long[] offsets() { return (long[]) raw[OFFSETS]; }
    /** A byte for each row, 0: null. null: no nulls. */
    public byte[] valid() { return (byte[]) raw[VALID]; }
    public int[] shapes() { return (int[]) raw[SHAPES]; }
    /** Files: numbers for Vcol.formatName. */
    public byte[] formats() { return (byte[]) raw[FORMATS]; }
    public ChronoUnit unit() { return UNITS[meta[M_UNIT]]; }
    public int places() { return meta[M_PLACES]; }
    public Column video() { return raw[VIDEO] == null ? null : new Column((Object[]) raw[VIDEO]); }
    public Column audio() { return raw[AUDIO] == null ? null : new Column((Object[]) raw[AUDIO]); }

    public boolean isNull(int row) {
        java.util.Objects.checkIndex(row, rows());
        byte[] v = valid();
        return (v != null && v[row] == 0) || (kind() == Kind.DATETIME && ((long[]) raw[VALUES])[row] == Long.MIN_VALUE);
    }

    private RuntimeException not(String what) { return new IllegalStateException("a column of kind " + kind() + " has no " + what); }

    /** A whole number, a date in units or a decimal without its point. Numbers without a sign come right up to 32 bits; of 64 bits these are the bits. Not asked about nulls. */
    public long getLong(int row) {
        Object v = raw[VALUES];
        boolean u = element() != 'i';
        if (kind() == Kind.ARRAY || element() == 'f') throw not("whole numbers");
        if (v instanceof long[] a) return a[row];
        if (v instanceof int[] a) return u ? Integer.toUnsignedLong(a[row]) : a[row];
        if (v instanceof short[] a) return u ? Short.toUnsignedLong(a[row]) : a[row];
        if (v instanceof byte[] a) return u ? Byte.toUnsignedLong(a[row]) : a[row];
        throw not("whole numbers");
    }

    public double getDouble(int row) {
        if (kind() == Kind.ARRAY) throw not("single numbers");
        if (raw[VALUES] instanceof double[] a) return a[row];
        if (raw[VALUES] instanceof float[] a) return a[row];
        long x = getLong(row);
        return element() == 'u' && x < 0 ? new BigInteger(Long.toUnsignedString(x)).doubleValue() : x;
    }

    public boolean getBoolean(int row) { return getLong(row) != 0; }

    private boolean named() { return (kind() == Kind.LABELS || kind() == Kind.ENUM) && raw[VALUES] != null; }

    /** The bytes of a text, document or file, as they are kept; null for a null. */
    public byte[] getBytes(int row) {
        if (isNull(row)) return null;
        int k = row;
        if (named()) k = ((int[]) raw[VALUES])[row]; else if (raw[DATA] == null) throw not("bytes");
        return Arrays.copyOfRange(data(), (int) offsets()[k], (int) offsets()[k + 1]);
    }

    /** A text, label or document (as JSON, in which no number loses a digit); any other value as Java writes it. */
    public String getString(int row) {
        if (isNull(row)) return null;
        if (kind() == Kind.CHAR) return Character.toString(((int[]) raw[VALUES])[row]);
        if (raw[DATA] == null) return String.valueOf(get(row));
        int k = named() ? ((int[]) raw[VALUES])[row] : row;
        long[] o = offsets();
        return new String(data(), (int) o[k], (int) (o[k + 1] - o[k]), StandardCharsets.UTF_8);
    }

    public BigDecimal getDecimal(int row) {
        if (kind() != Kind.DECIMAL) throw not("decimals");
        return isNull(row) ? null : BigDecimal.valueOf(((long[]) raw[VALUES])[row], places());
    }

    /** A date as a point in time, midnight UTC for days and longer units. */
    public Instant getInstant(int row) {
        if (kind() != Kind.DATETIME) throw not("dates");
        if (isNull(row)) return null;
        long v = ((long[]) raw[VALUES])[row];
        return switch (unit()) {
            case YEARS -> LocalDate.of(1970, 1, 1).plusYears(v).atStartOfDay().toInstant(ZoneOffset.UTC);
            case MONTHS -> LocalDate.of(1970, 1, 1).plusMonths(v).atStartOfDay().toInstant(ZoneOffset.UTC);
            case WEEKS -> Instant.EPOCH.plus(Math.multiplyExact(v, 7L), ChronoUnit.DAYS);
            default -> Instant.EPOCH.plus(v, unit());
        };
    }

    public ArrayValue getArray(int row) {
        if (kind() != Kind.ARRAY) throw not("arrays");
        if (isNull(row)) return null;
        int n = meta[M_DIMS];
        int[] s = shapes(), shape = meta[M_FIXED] != 0 ? s.clone() : Arrays.copyOfRange(s, row * n, (row + 1) * n);
        long[] at = starts();
        int from = (int) at[row], count = (int) (at[row + 1] - at[row]);
        Object part = Array.newInstance(raw[VALUES].getClass().getComponentType(), count);
        System.arraycopy(raw[VALUES], from, part, 0, count);
        return new ArrayValue(shape, part);
    }

    private synchronized long[] starts() {
        if (places != null) return places;
        int n = meta[M_DIMS];
        boolean fixed = meta[M_FIXED] != 0;
        int[] s = shapes();
        byte[] v = valid();
        long[] at = new long[rows() + 1];
        for (int r = 0; r < rows(); r++) {
            long m = !fixed && v != null && v[r] == 0 ? 0 : 1;
            for (int d = 0; d < n; d++) m *= s[fixed ? d : r * n + d];
            at[r + 1] = at[r] + m;
        }
        return places = at;
    }

    /** One value: Long, BigInteger (above Long, without a sign), Double, Boolean, Instant, BigDecimal, String (also documents, as JSON), byte[] (files), ArrayValue, or
     *  ArrayValue[2] with video and audio of a clip, Map (structs, and complex numbers that are arrays or whole), Complex, "1/3" (fractions); null for a null. */
    public Object get(int row) {
        if (isNull(row)) return null;
        switch (kind()) {
            case NUMBER:
                if (element() == 'b') return getBoolean(row);
                if (element() == 'f') return getDouble(row);
                long x = getLong(row);
                if (element() == 'u' && x < 0) return new BigInteger(Long.toUnsignedString(x));
                return x;
            case DATETIME: return getInstant(row);
            case DECIMAL: return getDecimal(row);
            case FILE: case BYTES: return getBytes(row);
            case STRUCT: case COMPLEX: case FRACTION: return parts(row);
            case ARRAY: return getArray(row);
            case CLIPS: return new ArrayValue[] {video().getArray(row), audio().getArray(row)};
            default: return getString(row);
        }
    }

    private Object parts(int row) {
        if (raw[DATA] == null) {                                            // made here, not read
            int k = 2 * row;
            return raw[VALUES] instanceof double[] d ? new Complex(d[k], d[k + 1]) : new Complex(((float[]) raw[VALUES])[k], ((float[]) raw[VALUES])[k + 1]);
        }
        /* a float that JSON does not have becomes a text: "NaN", "Infinity", "-Infinity" */
        Object v = Json.parse(NOT_JSON.matcher(getString(row)).replaceAll(m -> java.util.regex.Matcher.quoteReplacement(m.group().charAt(0) == '"' ? m.group() : '"' + m.group() + '"')));
        if (kind() == Kind.COMPLEX && v instanceof Map<?, ?> m && dtype() <= 0xA3 && !(m.get("re") instanceof List<?>)) return new Complex(real(m.get("re")), real(m.get("im")));
        return v;
    }
    private static final java.util.regex.Pattern NOT_JSON = java.util.regex.Pattern.compile("\"(?:[^\"\\\\]|\\\\.)*\"|-?Infinity|NaN");
    private static double real(Object x) { return x instanceof Number n ? n.doubleValue() : x == null ? Double.NaN : Double.parseDouble(x.toString()); }

    @Override public String toString() { return "Column[" + name() + ", " + kind() + ", " + rows() + " rows]"; }
}
