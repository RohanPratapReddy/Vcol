package vcol;

import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;

/**
 * The functions of javaport.c, in its order. Texts are UTF-8 bytes, handles are longs, columns are Object[] (see Column). Nothing is checked here: a handle that is closed must
 * not be used, and only one thread may use a table, scan, value, writer, database or session at a time.
 */
final class Native {
    private Native() { }

    static { load(); }

    /** -Dvcol.library=path, or the library in the jar, or the one in java.library.path. */
    private static void load() {
        String path = System.getProperty("vcol.library");
        if (path != null) { System.load(Path.of(path).toAbsolutePath().toString()); return; }
        String file = System.mapLibraryName("vcoljni");
        try (InputStream in = Native.class.getResourceAsStream("/native/" + System.getProperty("os.name") + "-" + System.getProperty("os.arch") + "/" + file)) {
            if (in != null) {
                Path copy = Files.createTempFile("vcoljni", file.substring(file.lastIndexOf('.')));
                try {
                    Files.copy(in, copy, StandardCopyOption.REPLACE_EXISTING);
                    System.load(copy.toString());
                } finally { Files.deleteIfExists(copy); }                   // once loaded it is not needed under its name
                return;
            }
        } catch (IOException e) {
            throw (UnsatisfiedLinkError) new UnsatisfiedLinkError("vcol: the library in the jar could not be copied: " + e.getMessage()).initCause(e);
        }
        System.loadLibrary("vcoljni");
    }

    static byte[] utf8(String s) { return s == null ? null : s.getBytes(StandardCharsets.UTF_8); }

    static byte[] must(String s) {
        if (s == null) throw VcolException.argument("a text is missing");
        return utf8(s);
    }

    static String text(byte[] b) { return b == null ? null : new String(b, StandardCharsets.UTF_8); }

    static byte[][] utf8(String[] list) {
        if (list == null) return null;
        byte[][] b = new byte[list.length][];
        for (int k = 0; k < b.length; k++) b[k] = must(list[k]);
        return b;
    }

    static native long open(byte[] path, long version);
    static native long openSafe(byte[] path, Object[] keys, byte[] file, long least, byte[] secret, int flags, Object[] sealKeys, byte[] sealPassword, byte[] sealSet, long minSeal, Object[] found);
    static native long openSealed(byte[] path, byte[] secret);
    static native void boxProgram(byte[] path);
    static native void tableClose(long table);
    static native Object[] tableInfo(long table);
    static native long[] tableStats(long table);
    static native void tableVerify(long table);
    static native Object[] tableRead(long table, int[] columns, long[] ranges, int threads);
    static native Object[] tableTake(long table, int[] columns, long[] rows);
    static native long[] tableFind(long table, int column, byte[] path, byte[] low, byte[] high);
    static native Object[] tableFindMany(long table, int column, Object[] keys);
    static native long[] tableFilter(long table, Object[] tests, boolean any);
    static native long[] tableRowIds(long table, long start, long count);
    static native byte[] tableField(long table, int column, long row, byte[] path);
    static native byte[] tableFields(long table, int column);
    static native void tableDump(long table, byte[] path, Object[] columns, long[] rows, long limit, int flags);

    static native long scanOpen(long table, int[] columns, long[] sizes, Object[] tests, boolean any);
    static native Object[] scanNext(long scan, long table, int[] columns);
    static native void scanSeek(long scan, long row);
    static native void scanClose(long scan);

    static native long valueOpen(long table, int column, long row, long[] size);
    static native int valueRead(long value, byte[] to, int offset, int count);
    static native void valueSeek(long value, long at);
    static native void valueClose(long value);

    static native long writerOpen(byte[] path, int mode, byte[] key, long rows, long bytes, Object[] options);
    static native void writerPush(long writer, long[] rows, Object[] columns, boolean begin);
    static native void writerMore(long writer, int column, byte[] data, int count);
    static native void writerEnd(long writer);
    static native void writerScan(long writer, long scan);
    static native void writerFlush(long writer);
    static native long[] writerFinish(long writer);
    static native void writerAbort(long writer);

    static native long write(int how, byte[] path, Object[] columns, Object[] options);
    static native long apply(byte[] path, Object[] changes, Object[] options);
    static native long dropColumns(byte[] path, Object[] names, Object[] options);
    static native long maintain(int what, byte[] path, long n, byte[] scope, Object[] options);
    static native Object[] versions(byte[] path);
    static native long[] changesPending(byte[] path);
    static native byte[] diff(byte[] path, long from, long to, byte[] scope);
    static native byte[] scopes(byte[] path);
    static native long importText(byte[] source, byte[] path, boolean lines, Object[] options);
    static native int fec(int what, byte[] path, int x);
    static native byte[] keygen(byte[] privateKey, byte[] publicKey, byte[] password);
    static native byte[] sign(byte[] path, byte[] privateKey, byte[] signature, byte[] password);
    static native byte[] checkSignature(byte[] path, byte[] publicKey, byte[] signature);
    static native byte[] signInside(byte[] path, byte[] privateKey, byte[] password, byte[] file, byte[] time, long version);
    static native void signRemove(byte[] path);
    static native void seal(byte[] path, byte[] out, byte[] secret, boolean open);
    static native byte[] version();
    static native long capabilities();
    static native byte[] formatName(int id);

    static native boolean isDatabase(byte[] path);
    static native byte[] tableAddress(byte[] path, byte[] database, byte[] table);
    static native long dbOpen(byte[] path, int wait, int flags, long memory);
    static native void dbClose(long db);
    static native void dbStop(long db, boolean on);
    static native long dbDo(long db, int what, byte[] a, byte[] b, Object[] json);
    static native byte[] dbExec(long db, byte[] sql, byte[] params, long most, long[] more);
    static native byte[] rowsNext(long rows, long most, boolean[] last);
    static native void rowsClose(long rows);
    static native byte[] dbDoc(long db, byte[] command);
    static native byte[] convert(boolean in, byte[] source, byte[] target, byte[] options);
    static native void backup(byte[] path, byte[] target);

    static native long keysOpen(long db, int sync, long memory);
    static native void keysFlush(long keys);
    static native void keysTick(long keys);
    static native void keysClose(long keys);
    static native long connOpen(long keys);
    static native void connClose(long conn);
    static native byte[] connRun(long conn, byte[] words);
    static native byte[] connMail(long conn);

    static native byte[] log(int what, byte[] options);
    static native byte[] work(int what, byte[] options);
    static native byte[] archive(byte[] options, byte[] data);
    static native byte[] fs(byte[] options, byte[] data);
    static native byte[] family(boolean perms, byte[] options);
    static native int tableColumn(long table, byte[] name);
    static native byte[] tableForm(long table, int column);
    static native byte[] submit(Workers.Job job, byte[] options);
    static native void logTo(VcolLog.Sink sink, byte[] levels);
}
