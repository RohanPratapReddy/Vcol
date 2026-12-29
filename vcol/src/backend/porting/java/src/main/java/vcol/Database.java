package vcol;

import java.util.Iterator;
import java.util.List;
import java.util.NoSuchElementException;
import java.util.function.Function;

/** A file with many databases and tables. Calls of several threads take turns. A transaction belongs to the Database, so give every one a Database of its own. */
public final class Database implements AutoCloseable {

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
        DATABASES = 14, TABLES = 15, CREATE_DB = 16, RENAME_DB = 17, DROP_DB = 18, RENAME = 19, DROP = 20, FOLD = 21, RULES = 22, TO_PLAIN = 23,
        CODE_LIST = 24, CODE_APPROVE = 25, CODE_PUT = 26, CODE_DROP = 27, CODE_CHECK = 28, LOGIN = 29,
        CODE_LOOK = 30, CODE_SET = 31, CODE_CHANGES = 32, CODE_USES = 33, CODE_ALTER = 34, CODE_IMPORT = 35, TRIAL = 36, CODE_STEP = 37, CODE_RIGHTS = 38, CODE_SHEET = 39, CODE_TEXT = 40;
    private static final int BATCH = 4096;

    private volatile long handle;
    private final Object stopLock = new Object();                           // cancel comes while another thread holds the lock of this object
    private Keys keys;

    private Database(long handle) { this.handle = handle; }

    public static Database open(String path) { return open(path, new Options()); }
    public static Database open(String path, Options o) {
        Database d = new Database(Native.dbOpen(Native.must(path), o.wait, o.flags, o.memory));
        try { if (o.database != null) d.use(o.database); } catch (Throwable e) { try { d.close(); } catch (VcolException x) { e.addSuppressed(x); } throw e; }
        return d;
    }

    private long handle() {
        if (handle == 0) throw new IllegalStateException("the database is closed");
        if (keys != null) throw new VcolException(VcolException.Code.BUSY, "the database is used for key commands until Keys.close");
        Native.dbStop(handle, false);                                       // every call begins here: a cancel that came too late for the last one must not end this one
        return handle;
    }

    private synchronized void run(int what, String a, String b) { Native.dbDo(handle(), what, Native.utf8(a), Native.utf8(b), null); }
    private String json(int what, String a) { return json(what, a, null); }
    private synchronized String json(int what, String a, String b) { Object[] j = new Object[1]; Native.dbDo(handle(), what, Native.utf8(a), Native.utf8(b), j); return Native.text((byte[]) j[0]); }

    /** One SQL command. Values belong into params ($1, ? or :name), never into the text. */
    public synchronized Result exec(String sql, Object... params) {
        return Cells.unpack(Native.dbExec(handle(), Native.must(sql), Cells.pack(params), 0, new long[1]));
    }

    /** The same for a large answer, whose rows become objects of Java some thousand at a time. Close it. */
    public synchronized Rows query(String sql, Object... params) {
        long[] more = new long[1];
        byte[] first = Native.dbExec(handle(), Native.must(sql), Cells.pack(params), BATCH, more);
        return new Rows(more[0], first);
    }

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

    /** One document command, such as {"find":"orders","filter":{}} -> its answer. Both are Extended JSON. An exception may have an answer too: VcolException.reply. */
    public synchronized String doc(String command) { return Native.text(Native.dbDoc(handle(), Native.must(command))); }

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
    /** Triggers, functions, procedures and scripts: {"revision","approved","hash","objects":[..]}. texts: with what they say. */
    public String programs(boolean texts) { return json(CODE_LIST, texts ? "text" : null); }
    /** They may run on this computer. hash: the one of the list that was shown. */
    public void approvePrograms(String hash) { run(CODE_APPROVE, hash, null); }
    /** A CREATE [OR REPLACE] command. revision: of the list it was made from, -1: whichever. */
    public void saveProgram(String text, long revision) { run(CODE_PUT, text, revision < 0 ? null : Long.toString(revision)); }
    public void dropProgram(String kind, String name) { run(CODE_DROP, kind, name); }
    /** Looks for mistakes: {"ok":true,..} or {"ok":false,"line","column","length","message"}. Nothing is saved, nothing runs. */
    public String checkProgram(String text) { return json(CODE_CHECK, text); }
    /** The text of a program, or of many commands, for an editor: words, all mistakes, the parts of the head, places of the commands, and what they name that is not there. */
    public String lookAtProgram(String text) { return json(CODE_LOOK, text); }
    /** {"text"}: the program with other settings, a JSON object with name, time, events, columns, table, each, condition, parameters, returns or body. Nothing is saved. */
    public String setProgram(String text, String settings) { return json(CODE_SET, text, settings); }
    /** What is different from the state that was approved last on this computer. */
    public String programChanges() { return json(CODE_CHANGES, null); }
    /** Where programs name a table, function, procedure or script. */
    public String programUses(String kind, String name) { return json(CODE_USES, kind, name); }
    /** {"kind","name","to": the new name,"off": true or false} as one change. revision: -1: whichever. */
    public void alterProgram(String spec, long revision) { run(CODE_ALTER, spec, revision < 0 ? null : Long.toString(revision)); }
    /** CREATE commands of programs, one after the other: all of them, or none. */
    public void importPrograms(String text, long revision) { run(CODE_IMPORT, text, revision < 0 ? null : Long.toString(revision)); }
    /** GRANT and REVOKE commands, one after the other as one change: all of them, or none. */
    public void changeRights(String text, long revision) { run(CODE_RIGHTS, text, revision < 0 ? null : Long.toString(revision)); }
    /** A test run: until endTrial nothing is saved, whatever the commands say about transactions. */
    public void beginTrial() { run(TRIAL, "on", null); }
    /** Takes everything back, and gives the COMMITs and the triggers AFTER COMMIT that were not done. */
    public String endTrial() { return json(TRIAL, null); }
    /** Starts and guides a run that stops at breakpoints and goes on step by step; ask and answer: vdb_code_step in db.h. */
    public String step(String ask) { return json(CODE_STEP, ask); }
    /** Commands that are written and run in the .qvcol itself: save, add, get, list, drop, clear, run, again; ask and answer: vdb_code_text in db.h. */
    public String texts(String ask) { return json(CODE_TEXT, ask); }
    /** Saves, reads, lists, renames and drops saved views of blocks; ask and answer: vdb_code_sheet in db.h. */
    public String sheet(String ask) { return json(CODE_SHEET, ask); }
    /** For files with SET RIGHTS passwords. */
    public void login(String name, String password) { run(LOGIN, name, password); }
    public void logout() { run(LOGIN, null, null); }
    public void checkpoint() { run(CHECKPOINT, null, null); }
    /** The file without dead bytes. into: as another file, or null. */
    public void vacuum(String into) { run(VACUUM, into, null); }

    /** Takes the file for key commands until that is closed. memory: for decoded values, 0: 256 MiB. */
    public synchronized Keys keys(Keys.Sync sync, long memory) { return keys = new Keys(this, Native.keysOpen(handle(), sync.ordinal(), memory)); }
    synchronized void keysClosed() { keys = null; }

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
