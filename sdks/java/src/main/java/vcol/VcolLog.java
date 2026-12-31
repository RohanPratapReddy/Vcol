package vcol;

import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;

/** Log and audit trail (tools/logs/logs.h, where the names of all options stand). VCOL_LOG, VCOL_LOG_DIR and VCOL_AUDIT work without these calls. Options may be null. */
public final class VcolLog {
    private VcolLog() { }

    private static final int START = 1, STOP = 2, FLUSH = 3, LEVELS = 4, LIMITS = 5, OUTPUT = 6, REMOVE = 7, METRICS = 8, END = 9, AUDIT_START = 20, AUDIT_STOP = 21, AUDIT_EVENT = 22,
        AUDIT_SIGN = 23, AUDIT_VERIFY = 24;
    private static final AtomicBoolean ending = new AtomicBoolean();

    private static String call(int what, Map<String, ?> options) { return Native.text(Native.log(what, options == null ? null : Native.utf8(Json.write(options)))); }

    private static void atExit() {                                          // what is left is written before the program ends
        if (ending.compareAndSet(false, true)) Runtime.getRuntime().addShutdownHook(new Thread(() -> {
            try { call(END, null); } catch (RuntimeException e) { System.err.println("vcol: " + e.getMessage()); }
        }, "vcol log end"));
    }

    /** Such as Map.of("level", "info,wal=trace", "dir", "/var/log/app"). */
    public static void start(Map<String, ?> options) { atExit(); call(START, options); }
    public static void stop() { call(STOP, null); }
    public static void flush(long timeoutMillis) { call(FLUSH, Map.of("timeout_ms", timeoutMillis)); }
    /** Sets levels, "info,wal=trace", unless null -> the level of every subsystem, as JSON. */
    public static String levels(String levels) { return call(LEVELS, levels == null ? null : Map.of("levels", levels)); }
    public static void limits(Map<String, ?> options) { call(LIMITS, options); }
    public static void addOutput(Map<String, ?> options) { call(OUTPUT, options); }
    public static void removeOutput(String name) { call(REMOVE, Map.of("name", name)); }
    /** JSON. */
    public static String metrics() { return call(METRICS, null); }
    public static String metricsText() { return call(METRICS, Map.of("text", true)); }

    /** Gives every record of the library to f, on the thread of the log, and starts the log if needed. levels: or null. */
    public static void to(Consumer<Map<String, Object>> f, String levels) { atExit(); Native.logTo(new Sink(Objects.requireNonNull(f)), Native.utf8(levels)); }

    /** Called by javaport.c with a JSON list of records. */
    static final class Sink {
        private final Consumer<Map<String, Object>> f;
        Sink(Consumer<Map<String, Object>> f) { this.f = f; }

        @SuppressWarnings("unchecked")
        void batch(byte[] json) {
            for (Object r : (List<Object>) Json.parse(Native.text(json))) {
                try { f.accept((Map<String, Object>) r); }
                catch (RuntimeException e) { System.err.println("vcol: a receiver of the log failed: " + e); }
            }
        }
    }

    /** Every change, signature, encryption and export of this process goes to a file from now on, on the disk before the call returns. key: a private key for signed marks; key,
     *  password and actor may be null. */
    public static void auditStart(String path, String key, String password, String actor) {
        atExit();
        call(AUDIT_START, some("path", path, "key", key, "password", password, "actor", actor));
    }
    /** An exception: events are missing in the trail. */
    public static void auditStop() { call(AUDIT_STOP, null); }
    /** outcome: "ok", "denied" or "error". resource, actor and meta may be null. */
    public static void auditEvent(String action, String resource, String actor, String outcome, Map<String, ?> meta) {
        call(AUDIT_EVENT, some("action", action, "resource", resource, "actor", actor, "outcome", outcome, "meta", meta));
    }
    /** The newest mark, as JSON. Keep it on another machine. */
    public static String auditSign() { return call(AUDIT_SIGN, null); }
    /** A report as JSON. keys: files with public keys, or null. */
    public static String auditVerify(String path, List<String> keys) { return call(AUDIT_VERIFY, some("path", path, "keys", keys)); }

    private static Map<String, Object> some(Object... pairs) {
        Map<String, Object> m = new java.util.LinkedHashMap<>();
        for (int k = 0; k < pairs.length; k += 2) if (pairs[k + 1] != null) m.put((String) pairs[k], pairs[k + 1]);
        return m;
    }
}
