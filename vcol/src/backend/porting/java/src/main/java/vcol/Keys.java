package vcol;

import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/** A Database that is used for key commands only, until close. Several threads may use it, each with a session of its own. */
public final class Keys implements AutoCloseable {
    /** When changes are written. EACH: every command is a commit; ALWAYS: answers come after their commit; EVERYSEC: a crash takes the last second; NO: by flush and close. */
    public enum Sync { EACH, ALWAYS, EVERYSEC, NO }

    private final Database db;
    private final long handle;
    private final Set<KeySession> sessions = new HashSet<>();
    private final ScheduledExecutorService ticker;
    private int running;
    private boolean closing, closed;

    Keys(Database db, long handle) {
        this.db = db;
        this.handle = handle;
        ticker = Executors.newSingleThreadScheduledExecutor(r -> { Thread t = new Thread(r, "vcol keys"); t.setDaemon(true); return t; });
        ticker.scheduleWithFixedDelay(() -> Native.keysTick(handle), 100, 100, TimeUnit.MILLISECONDS);      // expired keys, changes that are due
    }

    /** SELECT, MULTI, WATCH and SUBSCRIBE belong to a session. */
    public synchronized KeySession connect() {
        if (closing) throw new IllegalStateException("the keys are closed");
        KeySession s = new KeySession(this, Native.connOpen(handle));
        sessions.add(s);
        return s;
    }

    /* close waits for whoever is between enter and leave */
    synchronized void enter() { if (closing) throw new IllegalStateException("the keys are closed"); running++; }
    synchronized void leave() { running--; notifyAll(); }
    synchronized void left(KeySession s) { sessions.remove(s); }

    /** Writes what is not written yet. */
    public void flush() { enter(); try { Native.keysFlush(handle); } finally { leave(); } }

    /** Ends commands that wait, writes, closes all sessions and gives the Database back. If it cannot write, everything stays open. */
    @Override public void close() {
        List<KeySession> left;
        synchronized (this) {
            if (closed || closing) return;
            closing = true;
            boolean interrupted = false;
            db.stop(true);
            while (running > 0) try { wait(); } catch (InterruptedException e) { interrupted = true; }
            db.stop(false);
            if (interrupted) Thread.currentThread().interrupt();
            try { Native.keysFlush(handle); } catch (Throwable e) { closing = false; throw e; }
            closed = true;
            left = List.copyOf(sessions);
        }
        ticker.shutdown();
        boolean interrupted = false;
        for (boolean end = false; !end; ) try { end = ticker.awaitTermination(1, TimeUnit.MINUTES); } catch (InterruptedException e) { interrupted = true; }
        if (interrupted) Thread.currentThread().interrupt();
        for (KeySession s : left) s.close();
        try { Native.keysClose(handle); } finally { db.keysClosed(); }
    }
}
