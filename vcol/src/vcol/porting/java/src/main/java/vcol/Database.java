package vcol;

import java.util.Iterator;
import java.util.List;
import java.util.NoSuchElementException;
import java.util.function.Function;

/** A file with many databases and tables. Calls of several threads take turns. A transaction belongs to the Database, so give every one a Database of its own. */
public final class Database implements AutoCloseable {
    public enum Style { POSTGRES, MYSQL, SQLITE }

    /** Dates of SQL are texts, exactly as they are kept. */
    public record SqlDate(String text) { @Override public String toString() { return text; } }
    /** A document, in answers and as a parameter. */
    public record Document(String json) { @Override public String toString() { return json; } }

    /** Values: null, Boolean, Long, Double, BigDecimal (NaN: String), String, byte[], SqlDate, Document. changed: rows added, changed or removed; lastId: the last number that a
     *  counting column was given, 0: none; notice: what the command did not do as its words say. */
    public record Result(List<String> columns, List<Object[]> rows, long rowCount, long changed, long lastId, String notice) { }
    /** bad: how many rows break a rule; report: JSON. */
    public record Verified(long bad, String report) { }

    /** Every method gives this object back. */
    public static final class Options {
        private int flags, wait;
        private long memory;
        private String database;
        private Options flag(int f) { flags |= f; return this; }
        public Options create() { return flag(1); }
        public Options readOnly() { return flag(2); }
        public Options noCompanion() { return flag(4); }
        /** With a write-ahead log: a power cut may take the last commits. */
        public Options normal() { return flag(8); }
        /** Old values of UPDATE and DELETE leave the file with every change, not once when it is idle or closed; slow on large tables. */
        public Options purgeNow() { return flag(16); }
        /** For so many days what a change deletes or replaces can be got back, as with WriteOptions.keepDays. */
        public Options keepDays(int days) { flags = flags & 255 | Math.min(Math.max(days, 0), 3650000) << 8; return this; }
        /** For the lock of writers, 0: ten seconds. */
        public Options waitMillis(int ms) { wait = ms; return this; }
        /** For one command, 0: 256 MiB. */
        public Options memory(long bytes) { memory = bytes; return this; }
        public Options database(String name) { database = name; return this; }
    }

    private static final int USE = 1, BEGIN = 2, BEGIN_NOW = 3, COMMIT = 4, ROLLBACK = 5, SAVEPOINT = 6, RELEASE = 7, WAL_ON = 8, WAL_OFF = 9, CHECKPOINT = 10, VACUUM = 11, VERIFY = 12, STATE = 13,
        DATABASES = 14, TABLES = 15, CREATE_DB = 16, RENAME_DB = 17, DROP_DB = 18, RENAME = 19, DROP = 20, FOLD = 21, RULES = 22, TO_PLAIN = 23;
    private static final int BATCH = 4096;

    private volatile long handle;
    private final Object stopLock = new Object();                           // cancel comes while another thread holds the lock of this object
    private Redis redis;

    private Database(long handle) { this.handle = handle; }

    public static Database open(String path) { return open(path, new Options()); }
    public static Database open(String path, Options o) {
        Database d = new Database(Native.dbOpen(Native.must(path), o.wait, o.flags, o.memory));
        try { if (o.database != null) d.use(o.database); } catch (Throwable e) { try { d.close(); } catch (VcolException x) { e.addSuppressed(x); } throw e; }
        return d;
    }

    private long handle() {
        if (handle == 0) throw new IllegalStateException("the database is closed");
        if (redis != null) throw new VcolException(VcolException.Code.BUSY, "the database is used for Redis commands until Redis.close");
        Native.dbStop(handle, false);                                       // every call begins here: a cancel that came too late for the last one must not end this one
        return handle;
    }

    private synchronized void run(int what, String a, String b) { Native.dbDo(handle(), what, Native.utf8(a), Native.utf8(b), null); }
    private synchronized String json(int what, String a) { Object[] j = new Object[1]; Native.dbDo(handle(), what, Native.utf8(a), null, j); return Native.text((byte[]) j[0]); }

    /** One SQL command of PostgreSQL. Values belong into params ($1), never into the text. */
    public Result exec(String sql, Object... params) { return exec(Style.POSTGRES, sql, params); }
    public synchronized Result exec(Style style, String sql, Object... params) {
        return Cells.unpack(Native.dbExec(handle(), style.ordinal() + 1, Native.must(sql), Cells.pack(params), 0, new long[1]));
    }

    /** The same for a large answer, whose rows become objects of Java some thousand at a time. Close it. */
    public synchronized Rows query(Style style, String sql, Object... params) {
        long[] more = new long[1];
        byte[] first = Native.dbExec(handle(), style.ordinal() + 1, Native.must(sql), Cells.pack(params), BATCH, more);
        return new Rows(more[0], first);
    }
    public Rows query(String sql, Object... params) { return query(Style.POSTGRES, sql, params); }

    /** Goes on also after other commands. For one thread. */
    public static final class Rows implements Iterator<Object[]>, AutoCloseable {
        private long handle;
        private final Result head;
        private Iterator<Object[]> part;

        private Rows(long handle, byte[] first) { this.handle = handle; head = Cells.unpack(first); part = head.rows().iterator(); }

        public List<String> columns() { return head.columns(); }
        public long rowCount() { return head.rowCount(); }

        @Override public boolean hasNext() {
            while (!part.hasNext()) {
                if (handle == 0) return false;
                boolean[] last = new boolean[1];
                part = Cells.unpack(Native.rowsNext(handle, BATCH, last)).rows().iterator();
                if (last[0]) close();
            }
            return true;
        }
        @Override public Object[] next() { if (!hasNext()) throw new NoSuchElementException(); return part.next(); }
        @Override public void close() { long h = handle; handle = 0; if (h != 0) Native.rowsClose(h); }
    }

    /** One command of MongoDB, such as {"find":"orders","filter":{}} -> its answer. Both are Extended JSON. An exception may have an answer too: VcolException.reply. */
    public synchronized String mongo(String command) { return Native.text(Native.dbMongo(handle(), Native.must(command))); }

    /** Runs f in a transaction: commits when it is done, rolls back when it fails. now: takes the lock of writers at once, so the commit cannot conflict. */
    public synchronized <T> T transaction(boolean now, Function<Database, T> f) {
        begin(now);
        T r;
        try { r = f.apply(this); } catch (Throwable e) { undo(e); throw e; }
        try { commit(); } catch (VcolException e) { if (e.isBusy()) undo(e); throw e; }      // busy leaves it open, every other error has ended it
        return r;
    }
    private void undo(Throwable e) { try { rollback(); } catch (RuntimeException x) { e.addSuppressed(x); } }

    public void begin(boolean now) { run(now ? BEGIN_NOW : BEGIN, null, null); }
    public void commit() { run(COMMIT, null, null); }
    public void rollback() { run(ROLLBACK, null, null); }
    public void rollbackTo(String savepoint) { run(ROLLBACK, savepoint, null); }
    public void savepoint(String name) { run(SAVEPOINT, name, null); }
    public void release(String name) { run(RELEASE, name, null); }

    /** Where the names of tables are looked up. */
    public void use(String database) { run(USE, database, null); }
    /* These give JSON. */
    public String databases() { return json(DATABASES, null); }
    public String tables() { return json(TABLES, null); }
    public String rules(String table) { return json(RULES, table); }
    public String state() { return json(STATE, null); }
    /** settings: JSON, or null. */
    public void createDatabase(String name, String settings) { run(CREATE_DB, name, settings); }
    public void renameDatabase(String name, String to) { run(RENAME_DB, name, to); }
    public void dropDatabase(String name) { run(DROP_DB, name, null); }
    public void rename(String table, String to) { run(RENAME, table, to); }
    public void drop(String table) { run(DROP, table, null); }
    /** Writes one table in one piece. */
    public void fold(String table) { run(FOLD, table, null); }
    /** A table as a file of its own. */
    public void toPlain(String table, String path) { run(TO_PLAIN, table, path); }
    /** Tests every rule on every row. table: null for all. */
    public synchronized Verified verify(String table) {
        Object[] j = new Object[1];
        long bad = Native.dbDo(handle(), VERIFY, Native.utf8(table), null, j);
        return new Verified(bad, Native.text((byte[]) j[0]));
    }
    /** Small commits go to a log first. */
    public void wal(boolean on) { run(on ? WAL_ON : WAL_OFF, null, null); }
    public void checkpoint() { run(CHECKPOINT, null, null); }
    /** The file without dead bytes. into: as another file, or null. */
    public void vacuum(String into) { run(VACUUM, into, null); }

    /** Takes the file for Redis commands until that is closed. memory: for decoded values, 0: 256 MiB. */
    public synchronized Redis redis(Redis.Sync sync, long memory) { return redis = new Redis(this, Native.redisOpen(handle(), sync.ordinal(), memory)); }
    synchronized void redisClosed() { redis = null; }

    /** Ends the command that another thread runs now, with an exception there. */
    public void cancel() { stop(true); }
    void stop(boolean on) { synchronized (stopLock) { if (handle != 0) Native.dbStop(handle, on); } }

    /** Rolls an open transaction back. */
    @Override public synchronized void close() {
        if (handle == 0) return;
        long h = handle();
        synchronized (stopLock) { handle = 0; }
        Native.dbClose(h);
    }
}
