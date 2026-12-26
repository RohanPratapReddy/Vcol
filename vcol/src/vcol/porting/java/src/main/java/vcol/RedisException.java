package vcol;

/** An answer of Redis that begins with -, such as WRONGTYPE. */
public class RedisException extends RuntimeException {
    private static final long serialVersionUID = 1;
    RedisException(String message) { super(message, null, false, false); }
}
