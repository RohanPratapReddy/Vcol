// Host.java: the host for libraries in Java and Kotlin (.dmp/design/addon-libraries.md). `vcol addon attach NAME --java LIB.jar` lays it beside a copy of the jars and functions.json,
// as wrapper.java, which the user's java runs as one source file (no javac step, no annotation processors), and registers the folder as an add-on; Vcol starts it behind its locks with the user's java.
// It speaks the messages of addon-functions.md section 6. Found by itself: public static methods of the public classes in the jars (Kotlin: functions at the top of a file),
// whose inputs and result Vcol knows. An overloaded name needs a word that names the one meant: "call": "tax.Rates.vat(double,double)".
import java.io.*;
import java.lang.reflect.*;
import java.math.BigDecimal;
import java.net.URL;
import java.net.URLClassLoader;
import java.nio.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.time.*;
import java.util.*;
import java.util.jar.*;

public final class Host {
    static final int HELLO = 1, CALL = 8, DESCRIPTION = 64, IS = 65, REFUSED = 67, COLUMNS = 73, FAILED = 74;
    static final int NUMBER = 1, WHOLE = 2, DECIMAL = 3, TEXT = 4, YESNO = 5, DATE = 6, TIME = 7, BYTES = 8, LIST = 9;
    record Ty(int kind, int inner) {}
    record In(String name, Ty t, String def, boolean rep) {}
    record Fn(String name, Method m, List<In> in, Ty out, int kind, boolean same) {}
    static final List<Fn> fns = new ArrayList<>();

    static Ty of(Class<?> c) {
        if (c == double.class || c == Double.class || c == float.class || c == Float.class) return new Ty(NUMBER, 0);
        if (c == long.class || c == Long.class || c == int.class || c == Integer.class || c == short.class || c == Short.class) return new Ty(WHOLE, 0);
        if (c == boolean.class || c == Boolean.class) return new Ty(YESNO, 0);
        if (c == String.class) return new Ty(TEXT, 0);
        if (c == byte[].class) return new Ty(BYTES, 0);
        if (c == BigDecimal.class) return new Ty(DECIMAL, 2);
        if (c == LocalDate.class) return new Ty(DATE, 0);
        if (c == Instant.class) return new Ty(TIME, 0);
        if (c == double[].class) return new Ty(LIST, NUMBER);
        if (c == long[].class) return new Ty(LIST, WHOLE);
        return null;
    }
    static Ty parse(String s) {
        s = s.trim();
        if (s.startsWith("list of ")) { Ty i = parse(s.substring(8)); return new Ty(LIST, i.kind()); }
        if (s.startsWith("decimal")) { String p = s.substring(7).replaceAll("[() ]", ""); return new Ty(DECIMAL, p.isEmpty() ? 2 : Integer.parseInt(p)); }
        return switch (s) { case "number" -> new Ty(NUMBER, 0); case "whole" -> new Ty(WHOLE, 0); case "text" -> new Ty(TEXT, 0); case "yesno" -> new Ty(YESNO, 0); case "date" -> new Ty(DATE, 0); case "time" -> new Ty(TIME, 0); case "bytes" -> new Ty(BYTES, 0); default -> throw new IllegalArgumentException("'" + s + "' is no type"); };
    }

    // ---------------------------------------------------------------- a little JSON, enough for functions.json
    static int at; static String src;
    static Object json(String s) { src = s; at = 0; return value(); }
    static void ws() { while (at < src.length() && Character.isWhitespace(src.charAt(at))) at++; }
    static Object value() {
        ws(); char c = src.charAt(at);
        if (c == '{') { at++; Map<String, Object> m = new LinkedHashMap<>(); ws(); if (src.charAt(at) == '}') { at++; return m; } while (true) { ws(); String k = (String) value(); ws(); at++; m.put(k, value()); ws(); if (src.charAt(at++) == '}') return m; } }
        if (c == '[') { at++; List<Object> l = new ArrayList<>(); ws(); if (src.charAt(at) == ']') { at++; return l; } while (true) { l.add(value()); ws(); if (src.charAt(at++) == ']') return l; } }
        if (c == '"') { StringBuilder b = new StringBuilder(); at++; while (src.charAt(at) != '"') { char d = src.charAt(at++); if (d == '\\') { char e = src.charAt(at++); if (e == 'u') { b.append((char) Integer.parseInt(src.substring(at, at + 4), 16)); at += 4; } else b.append(switch (e) { case 'n' -> '\n'; case 't' -> '\t'; case 'r' -> '\r'; case 'b' -> '\b'; case 'f' -> '\f'; default -> e; }); } else b.append(d); } at++; return b.toString(); }
        if (src.startsWith("true", at)) { at += 4; return true; } if (src.startsWith("false", at)) { at += 5; return false; } if (src.startsWith("null", at)) { at += 4; return null; }
        int s = at; while (at < src.length() && "+-0123456789.eE".indexOf(src.charAt(at)) >= 0) at++; return Double.parseDouble(src.substring(s, at));
    }
    static String q(String s) { StringBuilder b = new StringBuilder("\""); for (char c : s.toCharArray()) { if (c == '"' || c == '\\') b.append('\\').append(c); else if (c < 32) b.append(String.format("\\u%04x", (int) c)); else b.append(c); } return b.append('"').toString(); }

    // ---------------------------------------------------------------- bytes
    static final ByteArrayOutputStream none = new ByteArrayOutputStream();
    static void u8(ByteArrayOutputStream o, int v) { o.write(v); }
    static void u32(ByteArrayOutputStream o, long v) { o.write((int) v); o.write((int) (v >> 8)); o.write((int) (v >> 16)); o.write((int) (v >> 24)); }
    static void text(ByteArrayOutputStream o, String s) { byte[] b = s.getBytes(StandardCharsets.UTF_8); u32(o, b.length); o.writeBytes(b); }
    static byte[] describe(String name, String version, String licence) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        u32(o, 2); text(o, name); text(o, version); text(o, licence); u32(o, 0); u32(o, 0); u32(o, 0); text(o, ""); u32(o, fns.size());
        for (Fn f : fns) {
            text(o, f.name()); u32(o, f.in().size());
            for (In i : f.in()) { text(o, i.name()); u8(o, i.t().kind()); u8(o, i.t().inner()); u8(o, i.def() != null ? 1 : 0); text(o, i.def() == null ? "" : i.def()); u8(o, i.rep() ? 1 : 0); u8(o, 0); text(o, ""); }
            u8(o, f.out().kind()); u8(o, f.out().inner()); u8(o, 1); u8(o, f.kind()); u8(o, f.same() ? 1 : 0); text(o, "");
        }
        return o.toByteArray();
    }
    static final OutputStream out = new BufferedOutputStream(new FileOutputStream(FileDescriptor.out), 1 << 16);
    static void send(int kind, byte[] body) throws IOException {
        int at = 0;
        do { int n = Math.min(body.length - at, 1 << 20); boolean more = at + n < body.length; out.write(kind | (more ? 128 : 0)); out.write(new byte[3]); out.write(new byte[] {(byte) n, (byte) (n >> 8), (byte) (n >> 16), (byte) (n >> 24)}); out.write(body, at, n); at += n; } while (at < body.length);
        out.flush();
    }
    static int size(int k) { return switch (k) { case NUMBER, WHOLE, DATE, TIME -> 8; case DECIMAL -> 16; case YESNO -> 1; default -> 0; }; }
    static List<Object[]> read(ByteBuffer b, int count) {
        List<Object[]> cols = new ArrayList<>();
        for (int c = 0; c < count; c++) {
            int kind = b.get() & 255, flags = b.get() & 255, inner = b.get() & 255; b.get(); int rows = b.getInt();
            byte[] blank = null; if ((flags & 1) != 0) { blank = new byte[(rows + 7) / 8]; b.get(blank); }
            Object[] v = new Object[rows]; int s = size(kind);
            if (s > 0) for (int r = 0; r < rows; r++) v[r] = switch (kind) { case NUMBER -> b.getDouble(); case WHOLE -> b.getLong(); case DATE -> LocalDate.ofEpochDay(b.getLong()); case TIME -> { long us = b.getLong(); yield Instant.ofEpochSecond(Math.floorDiv(us, 1000000L), Math.floorMod(us, 1000000L) * 1000L); } case YESNO -> b.get() != 0; default -> { long lo = b.getLong(), hi = b.getLong(); yield new BigDecimal(new java.math.BigInteger(1, ByteBuffer.allocate(16).putLong(hi).putLong(lo).array()).subtract(hi < 0 ? java.math.BigInteger.ONE.shiftLeft(128) : java.math.BigInteger.ZERO), inner); } };
            else {
                int[] offs = new int[rows + 1]; for (int r = 0; r <= rows; r++) offs[r] = b.getInt();
                byte[] body = new byte[offs[rows]]; b.get(body);
                for (int r = 0; r < rows; r++) {
                    byte[] p = Arrays.copyOfRange(body, offs[r], offs[r + 1]); ByteBuffer pb = ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN);
                    v[r] = kind == TEXT ? new String(p, StandardCharsets.UTF_8) : p;
                    if (kind == LIST) { if (inner == NUMBER) { double[] d = new double[p.length / 8]; pb.asDoubleBuffer().get(d); v[r] = d; } else { long[] l = new long[p.length / 8]; pb.asLongBuffer().get(l); v[r] = l; } }
                }
            }
            if (blank != null) for (int r = 0; r < rows; r++) if (((blank[r >> 3] >> (r & 7)) & 1) != 0) v[r] = null;
            cols.add(v);
        }
        return cols;
    }
    static byte[] write(Ty t, Object[] vals) {
        ByteArrayOutputStream data = new ByteArrayOutputStream(), body = new ByteArrayOutputStream(); int rows = vals.length; byte[] blank = new byte[(rows + 7) / 8]; boolean any = false;
        List<Integer> offs = new ArrayList<>(List.of(0)); ByteBuffer e = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN);
        for (int r = 0; r < rows; r++) {
            Object v = vals[r]; if (v == null) { blank[r >> 3] |= (byte) (1 << (r & 7)); any = true; }
            int s = size(t.kind()); e.clear();
            if (s > 0) {
                if (v == null) e.put(new byte[s]);
                else switch (t.kind()) {
                    case NUMBER -> e.putDouble(((Number) v).doubleValue());
                    case WHOLE -> { if (v instanceof Double || v instanceof Float) throw new ArithmeticException("a number with places where a whole number was described"); e.putLong(((Number) v).longValue()); }
                    case DATE -> e.putLong(((LocalDate) v).toEpochDay());
                    case TIME -> { Instant i = (Instant) v; e.putLong(Math.addExact(Math.multiplyExact(i.getEpochSecond(), 1000000L), i.getNano() / 1000)); }
                    case YESNO -> e.put((byte) (((Boolean) v) ? 1 : 0));
                    default -> { java.math.BigInteger x = ((BigDecimal) v).setScale(t.inner(), java.math.RoundingMode.UNNECESSARY).unscaledValue(); e.putLong(x.longValue()); e.putLong(x.shiftRight(64).longValue()); }
                }
                data.write(e.array(), 0, s);
            } else {
                byte[] p = new byte[0];
                if (v != null) {
                    if (t.kind() == TEXT) p = v.toString().getBytes(StandardCharsets.UTF_8);
                    else if (t.kind() == LIST) { if (v instanceof double[] d) { ByteBuffer x = ByteBuffer.allocate(8 * d.length).order(ByteOrder.LITTLE_ENDIAN); for (double y : d) x.putDouble(y); p = x.array(); } else { long[] d = (long[]) v; ByteBuffer x = ByteBuffer.allocate(8 * d.length).order(ByteOrder.LITTLE_ENDIAN); for (long y : d) x.putLong(y); p = x.array(); } }
                    else p = (byte[]) v;
                }
                body.writeBytes(p); offs.add(offs.get(offs.size() - 1) + p.length);
            }
        }
        ByteArrayOutputStream o = new ByteArrayOutputStream(); u8(o, t.kind()); u8(o, any ? 1 : 0); u8(o, t.inner()); u8(o, 0); u32(o, rows); if (any) o.writeBytes(blank);
        if (size(t.kind()) > 0) o.writeBytes(data.toByteArray()); else { for (int x : offs) u32(o, x); o.writeBytes(body.toByteArray()); }
        return o.toByteArray();
    }
    static byte[] readMessage(DataInputStream in, int[] kind) throws IOException {
        ByteArrayOutputStream body = new ByteArrayOutputStream();
        while (true) {
            int k = in.read(); if (k < 0) return null; in.readFully(new byte[3]);
            byte[] l = new byte[4]; in.readFully(l); int n = ByteBuffer.wrap(l).order(ByteOrder.LITTLE_ENDIAN).getInt();
            byte[] p = new byte[n]; in.readFully(p); body.writeBytes(p); kind[0] = k & 127; if ((k & 128) == 0) return body.toByteArray();
        }
    }
    static Object fit(Object v, Class<?> c) {                       // exactly, or an error: never rounded in silence
        if (v == null) { if (c.isPrimitive()) throw new IllegalArgumentException("a blank where the library takes no blank"); return null; }
        if (c == int.class || c == Integer.class) { long x = (Long) v; if (x != (int) x) throw new ArithmeticException(x + " is too large for an int"); return (int) x; }
        if (c == short.class || c == Short.class) { long x = (Long) v; if (x != (short) x) throw new ArithmeticException(x + " is too large for a short"); return (short) x; }
        if (c == float.class || c == Float.class) return (float) (double) (Double) v;
        return v;
    }

    @SuppressWarnings("unchecked")
    public static void main(String[] a) throws Exception {
        String source = System.getProperty("jdk.launcher.sourcefile");    // started as `java wrapper.java`, as vcol addon attach lays it out
        Path here = source != null ? Paths.get(source).toAbsolutePath().getParent() : Paths.get(Host.class.getProtectionDomain().getCodeSource().getLocation().toURI());
        if (!Files.isDirectory(here)) here = here.getParent();
        Map<String, Object> cfg = (Map<String, Object>) json(Files.readString(here.resolve("functions.json")));
        Map<String, Map<String, Object>> words = new LinkedHashMap<>();
        for (Object w : (List<Object>) cfg.getOrDefault("func", List.of())) if (w instanceof Map<?, ?> m && m.get("call") instanceof String c) words.put(c, (Map<String, Object>) m);
        List<String> ready = new ArrayList<>(), word = new ArrayList<>(), never = new ArrayList<>(); Set<String> seen = new HashSet<>();
        List<URL> urls = new ArrayList<>(); Path lib = here.resolve("lib");
        try (DirectoryStream<Path> d = Files.newDirectoryStream(lib, "*.jar")) { for (Path p : d) urls.add(p.toUri().toURL()); }
        URLClassLoader loader = new URLClassLoader(urls.toArray(new URL[0]), Host.class.getClassLoader());
        Map<String, List<Method>> byName = new TreeMap<>();
        for (URL u : urls) try (JarFile j = new JarFile(new File(u.toURI()))) {
            for (JarEntry e : Collections.list(j.entries())) {
                String n = e.getName(); if (!n.endsWith(".class") || n.contains("$") || n.startsWith("META-INF") || n.endsWith("module-info.class")) continue;
                Class<?> c; try { c = Class.forName(n.substring(0, n.length() - 6).replace('/', '.'), false, loader); } catch (Throwable t) { never.add("{\"call\":" + q(n) + ",\"why\":" + q("it cannot be loaded: " + t) + "}"); continue; }
                if (!Modifier.isPublic(c.getModifiers())) continue;
                for (Method m : c.getDeclaredMethods()) if (Modifier.isPublic(m.getModifiers()) && Modifier.isStatic(m.getModifiers()) && !m.isSynthetic()) byName.computeIfAbsent(c.getName() + "." + m.getName(), k -> new ArrayList<>()).add(m);
            }
        }
        for (var en : byName.entrySet()) {
            String call = en.getKey(); seen.add(call);
            for (Method m : en.getValue()) {
                String sig = call + "(" + String.join(",", Arrays.stream(m.getParameterTypes()).map(Class::getSimpleName).toList()) + ")"; seen.add(sig);
                Map<String, Object> w = words.containsKey(sig) ? words.get(sig) : en.getValue().size() == 1 ? words.get(call) : null;
                if (w != null && Boolean.FALSE.equals(w.get("on"))) continue;
                String name = (w != null && w.get("name") instanceof String s ? s : m.getName()).toUpperCase(Locale.ROOT);
                try {
                    List<In> in = new ArrayList<>(); Ty o;
                    if (w != null) { for (Object i : (List<Object>) w.getOrDefault("in", List.of())) { Map<String, Object> x = (Map<String, Object>) i; in.add(new In((String) x.get("name"), parse((String) x.get("type")), x.get("default") == null ? null : x.get("default").toString(), Boolean.TRUE.equals(x.get("repeated")))); } o = parse((String) w.get("out")); }
                    else {
                        if (en.getValue().size() > 1) { word.add("{\"call\":" + q(sig) + ",\"why\":\"the name has several meanings: give a word for the one meant\"}"); continue; }
                        Parameter[] ps = m.getParameters(); String miss = null;
                        for (Parameter p : ps) { Ty t = of(p.getType()); if (t == null) { miss = "the type " + p.getType().getSimpleName() + " of " + p.getName(); break; } in.add(new In(p.isNamePresent() ? p.getName() : p.getName(), t, null, false)); }
                        o = of(m.getReturnType()); if (miss == null && o == null) miss = "its result of the type " + m.getReturnType().getSimpleName();
                        if (miss != null) { word.add("{\"call\":" + q(sig) + ",\"why\":" + q("not known: " + miss) + "}"); continue; }
                    }
                    fns.add(new Fn(name, m, in, o, w != null && w.get("kind") instanceof String k ? switch (k) { case "all" -> 2; case "list" -> 3; default -> 1; } : 1, w != null && Boolean.TRUE.equals(w.get("same"))));
                    ready.add("{\"call\":" + q(sig) + ",\"name\":" + q(name) + ",\"from\":" + q(w != null ? "word" : "types") + "}");
                } catch (RuntimeException ex) { word.add("{\"call\":" + q(sig) + ",\"why\":" + q("the word for it is wrong: " + ex.getMessage()) + "}"); }
            }
        }
        for (String c : words.keySet()) if (!seen.contains(c)) never.add("{\"call\":" + q(c) + ",\"why\":\"there is a word for it, and the library has no such function\"}");
        String w0 = a.length > 0 ? a[0] : "";
        if (w0.equals("look")) { out.write(("{\"ready\":[" + String.join(",", ready) + "],\"word\":[" + String.join(",", word) + "],\"not\":[" + String.join(",", never) + "]}").getBytes(StandardCharsets.UTF_8)); out.flush(); return; }
        byte[] about = describe((String) cfg.get("addon"), String.valueOf(cfg.getOrDefault("version", "1")), String.valueOf(cfg.getOrDefault("licence", "")));
        if (w0.equals("describe")) { if (fns.isEmpty()) { System.err.println("no function is ready: vcol addon look"); System.exit(1); } send(DESCRIPTION, about); return; }
        if (w0.equals("check")) return;
        if (!w0.equals("serve")) { System.err.println("this is a host of Vcol for libraries in Java"); System.exit(2); }
        DataInputStream in = new DataInputStream(new BufferedInputStream(new FileInputStream(FileDescriptor.in), 1 << 16)); int[] kind = new int[1]; List<Object[]> pieces = null;
        for (byte[] b; (b = readMessage(in, kind)) != null; ) {
            if (kind[0] == HELLO) { send(IS, about); continue; }
            if (kind[0] != CALL) { ByteArrayOutputStream o = new ByteArrayOutputStream(); u8(o, 1); text(o, "this add-on has only functions"); send(REFUSED, o.toByteArray()); continue; }
            ByteBuffer bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN); int index = bb.getInt(), rows = bb.getInt(), count = bb.getShort() & 0xffff; boolean more = bb.get() != 0; bb.get();
            Fn f = fns.get(index); List<Object[]> cols = read(bb, count);
            if (f.kind() != 1) { if (pieces == null) pieces = cols; else for (int k = 0; k < cols.size(); k++) { Object[] x = pieces.get(k), y = cols.get(k), z = Arrays.copyOf(x, x.length + y.length); System.arraycopy(y, 0, z, x.length, y.length); pieces.set(k, z); } if (more) continue; cols = pieces; pieces = null; rows = cols.isEmpty() ? 0 : cols.get(0).length; }
            Class<?>[] pt = f.m().getParameterTypes(); Object[] res;
            try {
                if (f.kind() == 1) {
                    res = new Object[rows];
                    for (int r = 0; r < rows; r++) {
                        try { Object[] args = new Object[pt.length]; for (int k = 0; k < pt.length && k < cols.size(); k++) args[k] = fit(cols.get(k)[r], pt[k]); res[r] = f.m().invoke(null, args); }
                        catch (Throwable t) { Throwable c = t instanceof InvocationTargetException i ? i.getCause() : t; res[r] = null; ByteArrayOutputStream o = new ByteArrayOutputStream(); u32(o, r); String s = c.getClass().getSimpleName() + ": " + c.getMessage(); text(o, s.length() > 200 ? s.substring(0, 200) : s); send(FAILED, o.toByteArray()); }
                    }
                } else { Object v = f.m().invoke(null, cols.toArray()); res = f.kind() == 2 ? new Object[] {v} : v instanceof double[] d ? Arrays.stream(d).boxed().toArray() : (Object[]) v; }
                ByteArrayOutputStream o = new ByteArrayOutputStream(); o.write(1); o.write(0); o.writeBytes(write(f.out(), res)); send(COLUMNS, o.toByteArray());
            } catch (Throwable t) { Throwable c = t instanceof InvocationTargetException i ? i.getCause() : t; ByteArrayOutputStream o = new ByteArrayOutputStream(); u32(o, 0xffffffffL); String s = c.getClass().getSimpleName() + ": " + c.getMessage(); text(o, s.length() > 200 ? s.substring(0, 200) : s); send(FAILED, o.toByteArray()); }
        }
    }
}
