package vcol;

import java.math.BigDecimal;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Just enough JSON for options and records, so that the package needs no other one. Documents are given as texts: read them with the library of your program, or with this. */
public final class Json {
    private final String s;
    private int at;

    private Json(String s) { this.s = s; }

    /** Map, List, String, Long, BigDecimal, Boolean or null. */
    public static Object parse(String text) {
        if (text == null) return null;
        Json j = new Json(text);
        Object v = j.value(0);
        j.space();
        if (j.at != text.length()) throw j.bad();
        return v;
    }

    private VcolException bad() { return VcolException.argument("bad JSON at place " + at); }
    private void space() { while (at < s.length() && " \t\r\n".indexOf(s.charAt(at)) >= 0) at++; }
    private boolean next(char c) { space(); if (at < s.length() && s.charAt(at) == c) { at++; return true; } return false; }
    private void need(char c) { if (!next(c)) throw bad(); }
    private Object word(String w, Object v) { if (!s.startsWith(w, at)) throw bad(); at += w.length(); return v; }

    private Object value(int deep) {
        space();
        if (at >= s.length() || deep > 1000) throw bad();
        char c = s.charAt(at);
        switch (c) {
            case '{': {
                at++;
                Map<String, Object> m = new LinkedHashMap<>();
                if (next('}')) return m;
                do { space(); String k = string(); need(':'); m.put(k, value(deep + 1)); } while (next(','));
                need('}');
                return m;
            }
            case '[': {
                at++;
                List<Object> l = new ArrayList<>();
                if (next(']')) return l;
                do l.add(value(deep + 1)); while (next(','));
                need(']');
                return l;
            }
            case '"': return string();
            case 't': return word("true", true);
            case 'f': return word("false", false);
            case 'n': return word("null", null);
            default:
        }
        int from = at;
        while (at < s.length() && "+-.0123456789eE".indexOf(s.charAt(at)) >= 0) at++;
        String n = s.substring(from, at);
        try {
            BigDecimal d = new BigDecimal(n);
            if (n.indexOf('.') < 0 && n.indexOf('e') < 0 && n.indexOf('E') < 0 && d.precision() <= 18) return d.longValueExact();
            return d;
        } catch (NumberFormatException e) { at = from; throw bad(); }
    }

    private String string() {
        if (at >= s.length() || s.charAt(at) != '"') throw bad();
        StringBuilder b = new StringBuilder();
        for (at++; at < s.length(); ) {
            char c = s.charAt(at++);
            if (c == '"') return b.toString();
            if (c != '\\') { b.append(c); continue; }
            if (at >= s.length()) break;
            switch (c = s.charAt(at++)) {
                case 'b' -> b.append('\b');
                case 'f' -> b.append('\f');
                case 'n' -> b.append('\n');
                case 'r' -> b.append('\r');
                case 't' -> b.append('\t');
                case '"', '\\', '/' -> b.append(c);
                case 'u' -> {
                    int x = 0;
                    for (int k = 0; k < 4; k++, at++) { int d = at < s.length() ? Character.digit(s.charAt(at), 16) : -1; if (d < 0) throw bad(); x = x * 16 + d; }
                    b.append((char) x);
                }
                default -> throw bad();
            }
        }
        throw bad();
    }

    /** Maps, Iterables, numbers, booleans and null; everything else as a text. */
    public static String write(Object v) { StringBuilder b = new StringBuilder(); write(b, v); return b.toString(); }

    private static void write(StringBuilder b, Object v) {
        if (v == null || v instanceof Boolean) b.append(v);
        else if (v instanceof Number) {
            if ((v instanceof Double || v instanceof Float) && !Double.isFinite(((Number) v).doubleValue())) throw VcolException.argument("JSON has no " + v);
            b.append(v);
        } else if (v instanceof Map<?, ?> m) {
            char c = '{';
            for (Map.Entry<?, ?> e : m.entrySet()) { b.append(c); quote(b, String.valueOf(e.getKey())); b.append(':'); write(b, e.getValue()); c = ','; }
            b.append(m.isEmpty() ? "{}" : "}");
        } else if (v instanceof Iterable<?> l) {
            char c = '[';
            for (Object x : l) { b.append(c); write(b, x); c = ','; }
            b.append(c == '[' ? "[]" : "]");
        } else quote(b, v.toString());
    }

    private static void quote(StringBuilder b, String s) {
        b.append('"');
        for (int k = 0; k < s.length(); k++) {
            char c = s.charAt(k);
            if (c == '"' || c == '\\') b.append('\\').append(c);
            else if (c < 32) b.append(String.format("\\u%04x", (int) c));
            else b.append(c);
        }
        b.append('"');
    }
}
