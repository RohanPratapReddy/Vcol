package vcol;

import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** One session. Its commands run one after another; one that waits, such as BLPOP, holds its thread. */
public final class RedisSession implements AutoCloseable {
    private final Redis redis;
    private long handle;
    private List<Object> mail = new ArrayList<>();

    RedisSession(Redis redis, long handle) { this.redis = redis; this.handle = handle; }

    private long handle() { if (handle == 0) throw new IllegalStateException("the session is closed"); return handle; }

    /** One command. Words: texts, numbers or byte[]. The answer: null, String, Long, BigInteger, Double, Boolean, List or Map; an error is thrown as a RedisException, inside of a
     *  list it stays a value. */
    public Object run(Object... words) { return readable(runBytes(words)); }

    /** The same with values as byte[]. */
    public synchronized Object runBytes(Object... words) {
        byte[] a, w = Cells.words(words);
        redis.enter();
        try { a = Native.connRun(handle(), w); } finally { redis.leave(); }
        if (a == null || a.length == 0) return null;                        // CLIENT REPLY OFF
        Reply r = new Reply(a);
        Object v = r.next();
        while (r.at < a.length) mail.add(r.next());                         // SUBSCRIBE a b: an answer for each
        if (v instanceof RedisException e) throw e;
        return v;
    }

    /** The messages of channels that came in since. */
    public synchronized List<Object> messages() {
        byte[] a;
        redis.enter();
        try { a = Native.connMail(handle()); } finally { redis.leave(); }
        List<Object> l = mail;
        mail = new ArrayList<>();
        if (a != null) for (Reply r = new Reply(a); r.at < a.length; ) l.add(r.next());
        l.replaceAll(RedisSession::readable);
        return l;
    }

    @Override public synchronized void close() {
        if (handle == 0) return;
        Native.connClose(handle);
        handle = 0;
        redis.left(this);
    }

    private static Object readable(Object v) {
        if (v instanceof byte[] b) return Native.text(b);
        if (v instanceof List<?> l) { List<Object> r = new ArrayList<>(); for (Object x : l) r.add(readable(x)); return r; }
        if (v instanceof Map<?, ?> m) { Map<Object, Object> r = new LinkedHashMap<>(); m.forEach((k, x) -> r.put(k, readable(x))); return r; }
        return v;
    }

    /** Values of the protocol of Redis, version 2 or 3. */
    private static final class Reply {
        final byte[] b;
        int at;

        Reply(byte[] b) { this.b = b; }

        private static VcolException bad() { return new VcolException(VcolException.Code.OTHER, "a bad answer"); }

        Object next() {
            int from = at + 1, end = from;
            while (end + 1 < b.length && (b[end] != '\r' || b[end + 1] != '\n')) end++;
            if (end + 1 >= b.length) throw bad();
            char type = (char) b[at];
            String line = new String(b, from, end - from, StandardCharsets.UTF_8);
            at = end + 2;
            switch (type) {
                case '+': return line;
                case '-': return new RedisException(line);
                case '_': return null;
                case '#': return line.equals("t");
                case ':': return Long.parseLong(line);
                case '(': return new BigInteger(line);
                case ',': return switch (line) { case "inf" -> Double.POSITIVE_INFINITY; case "-inf" -> Double.NEGATIVE_INFINITY; case "nan" -> Double.NaN; default -> Double.parseDouble(line); };
                default:
            }
            int n = Integer.parseInt(line);
            switch (type) {
                case '$': case '=': case '!': {
                    if (n < 0) return null;
                    if (n > b.length - at - 2) throw bad();
                    byte[] v = Arrays.copyOfRange(b, at, at + n);
                    at += n + 2;
                    return type == '!' ? new RedisException(Native.text(v)) : v;
                }
                case '*': case '~': case '>': {
                    if (n < 0) return null;
                    List<Object> l = new ArrayList<>();
                    for (; n > 0; n--) l.add(next());
                    return l;
                }
                case '%': case '|': {
                    Map<Object, Object> m = new LinkedHashMap<>();
                    for (; n > 0; n--) { Object k = readable(next()); m.put(k, next()); }
                    return m;
                }
                default: throw bad();
            }
        }
    }
}
