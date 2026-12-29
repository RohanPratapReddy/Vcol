package vcol;

import java.nio.charset.StandardCharsets;

/** An error of the library. */
public class VcolException extends RuntimeException {
    private static final long serialVersionUID = 1;

    /** The codes of C, -1 to -15. */
    public enum Code { ARGUMENT, NOT_FOUND, EXISTS, PERMISSION, IO, BUSY, FULL, CORRUPT, SCHEMA, DATA, LIMIT, CONFLICT, FENCED, UNSUPPORTED, OTHER }

    private final Code code;
    private final String reply;

    VcolException(byte[] message, int code, byte[] reply) {                 // called by javaport.c
        super(new String(message, StandardCharsets.UTF_8));
        this.code = code < 0 && code >= -Code.values().length ? Code.values()[-code - 1] : Code.OTHER;
        this.reply = reply == null ? null : new String(reply, StandardCharsets.UTF_8);
    }

    VcolException(Code code, String message) {
        super(message);
        this.code = code;
        this.reply = null;
    }

    static VcolException argument(String message) { return new VcolException(Code.ARGUMENT, message); }

    public Code code() { return code; }

    /** The answer of a document command, which is there after an error too; else null. */
    public String reply() { return reply; }

    /** Another program holds the lock: the same call may work later. */
    public boolean isBusy() { return code == Code.BUSY; }

    /** Another writer changed the same rows: begin again. */
    public boolean isConflict() { return code == Code.CONFLICT; }
}
