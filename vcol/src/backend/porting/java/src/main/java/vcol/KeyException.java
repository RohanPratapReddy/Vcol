package vcol;

/** An answer to a key command that begins with -, such as WRONGTYPE. */
public class KeyException extends RuntimeException {
    private static final long serialVersionUID = 1;
    KeyException(String message) { super(message, null, false, false); }
}
