"""foreign.py VCOL [archives|sqlite]: files of other programs as a source: .zip and .tar into an archive, a database file of SQLite into a database. The files are made by the modules of Python, and compared with what they read"""
import gzip, io, json, os, random, shutil, sqlite3, struct, subprocess, sys, tarfile, tempfile, zipfile
V = os.path.abspath(sys.argv[1]); D = tempfile.mkdtemp(prefix="foreign-"); bad = 0; n = 0; PART = sys.argv[2] if len(sys.argv) > 2 else ""
def ok(is_, what, more=""):
    global bad, n
    n += 1
    if not is_: bad += 1; print("WRONG", what, str(more)[:600])
def run(*a):
    r = subprocess.run([V, *a], capture_output=True, timeout=120); return r.returncode, r.stdout, r.stderr.decode(errors="replace")
def p(x): return os.path.join(D, x)
def pack(src, name):
    out, back = p(name + ".vcol"), p(name + ".back"); c, o, e = run("archive", out, "pack", src); shutil.rmtree(back, ignore_errors=True)
    if os.path.exists(out): r = run("archive", out, "unpack", back); ok(r[0] == 0, name + " unpack", r)
    left = [x for x in os.listdir(D) if ".unpack-" in x or ".new-" in x]; ok(not left, name + " leaves nothing behind", left); return c, back, e
def same(back, want, name):
    got = {}
    for r, ds, fs in os.walk(back):
        for f in fs: q = os.path.join(r, f); got[os.path.relpath(q, back)] = os.readlink(q).encode() if os.path.islink(q) else open(q, "rb").read()
    ok(got == want, name, (sorted(set(got) ^ set(want)), [k for k in want if k in got and got[k] != want[k]]))

random.seed(5)
def archives():
    big = bytes(random.randrange(256) for _ in range(300000)) * 5
    files = {"a.txt": b"hello\n", "leer": b"", "d/e/f.bin": big, "d/\u00fcml\u00e4ut \u4e2d.txt": "\u00e4".encode() * 9000}
    for how, nm in ((zipfile.ZIP_STORED, "stored"), (zipfile.ZIP_DEFLATED, "deflated")):
        with zipfile.ZipFile(p(nm + ".zip"), "w", how) as z:
            for k, v in files.items(): z.writestr(zipfile.ZipInfo(k, (2020, 2, 3, 4, 5, 6)), v, compress_type=how)
            z.mkdir("empty") if hasattr(z, "mkdir") else None
        c, b, e = pack(p(nm + ".zip"), nm); ok(c == 0, nm, e); same(b, files, nm); ok(os.path.isdir(b + "/empty") or not hasattr(zipfile.ZipFile, "mkdir"), nm + ": an empty folder")
        ok(int(os.stat(b + "/a.txt").st_mtime) == int(__import__("time").mktime((2020, 2, 3, 4, 5, 6, 0, 0, -1))), nm + ": the time")
    for ext, mode in ((".tar", "w"), (".tar.gz", "w:gz"), (".tgz", "w:gz")):
        for fmt, f in (("pax", tarfile.PAX_FORMAT), ("gnu", tarfile.GNU_FORMAT)):
            nm = "t" + fmt + ext.replace(".", ""); long_ = "x" * 90 + "/" + "y" * 120 + "/z.txt"
            with tarfile.open(p(nm + ext), mode, format=f) as t:
                for k, v in list(files.items()) + [(long_, b"long")]: i = tarfile.TarInfo(k); i.size = len(v); i.mtime = 1600000000.5; i.mode = 0o750; t.addfile(i, io.BytesIO(v))
                i = tarfile.TarInfo("s"); i.type = tarfile.SYMTYPE; i.linkname = "d/e/f.bin"; t.addfile(i)
                i = tarfile.TarInfo("h"); i.type = tarfile.LNKTYPE; i.linkname = "a.txt"; t.addfile(i)
            c, b, e = pack(p(nm + ext), nm); ok(c == 0, nm, e); same(b, {**files, long_: b"long", "s": b"d/e/f.bin", "h": b"hello\n"}, nm); ok(os.stat(b + "/a.txt").st_mode & 0o777 == 0o750, nm + ": the mode", oct(os.stat(b + "/a.txt").st_mode))
    if shutil.which("zstd"): subprocess.run(["zstd", "-q", p("tpaxtar.tar"), "-o", p("z.tar.zst")], check=True); c, b, e = pack(p("z.tar.zst"), "zst"); ok(c == 0 and os.path.exists(b + "/a.txt"), "zst", e)
    # hostile: nothing outside, the rest is there, and it is told
    with tarfile.open(p("evil.tar"), "w") as t:
        def add(k, v=b"evil", **m):
            i = tarfile.TarInfo(k); i.size = 0 if m else len(v)
            for a, w in m.items(): setattr(i, a, w)
            t.addfile(i, io.BytesIO(v))
        add("good.txt", b"good"); add("../out1.txt"); add(D + "/out2.txt"); add("a/../../out3.txt"); add("l", type=tarfile.SYMTYPE, linkname=D); add("l/out4.txt"); add("m", type=tarfile.SYMTYPE, linkname="../.."); add("q/ok", type=tarfile.SYMTYPE, linkname="../good.txt")
        add("hard", type=tarfile.LNKTYPE, linkname="../../../etc/hostname"); add("dev", type=tarfile.CHRTYPE); add("fifo", type=tarfile.FIFOTYPE); add("p", type=tarfile.SYMTYPE, linkname="q/../../.."); add("setuid", b"x")
    c, b, e = pack(p("evil.tar"), "evil"); ok(not [x for x in os.listdir(D) if x.startswith("out")] and not os.path.exists(os.path.join(os.path.dirname(D), "out1.txt")), "nothing gets out"); ok(c != 0 and e.count("left out") >= 6, "it is told", e)
    ok(open(b + "/good.txt").read() == "good" and os.readlink(b + "/q/ok") == "../good.txt" and not os.path.lexists(b + "/m") and not os.path.lexists(b + "/p") and not os.path.lexists(b + "/hard") and open(b + "/l/out4.txt").read() == "evil", "what is good stays", os.listdir(b))
    with zipfile.ZipFile(p("evil.zip"), "w") as z:
        z.writestr("../out1", "x"); z.writestr("/out2", "x"); z.writestr("ok", "fine"); i = zipfile.ZipInfo("ln"); i.create_system = 3; i.external_attr = 0o120777 << 16; z.writestr(i, "/etc/passwd")
    c, b, e = pack(p("evil.zip"), "evilz"); same(b, {"ok": b"fine"}, "evil.zip"); ok(c != 0, "evil.zip is told", e)
    # damaged: never a crash, never a wrong file without a word
    z = open(p("deflated.zip"), "rb").read(); t = gzip.decompress(open(p("tpaxtargz.tar.gz"), "rb").read())
    for k in range(60):
        for kind, raw in (("zip", z), ("tar", t)):
            x = bytearray(raw)
            if k % 3 == 0: x = x[:random.randrange(1, len(x))]
            elif k % 3 == 1:
                for _ in range(3): x[random.randrange(max(0, len(x) - 900), len(x)) if k % 2 else random.randrange(len(x))] = random.randrange(256)
            else: x[random.randrange(min(3000, len(x)))] ^= 1 << random.randrange(8)
            q = p("hurt." + kind); open(q, "wb").write(x); out = p("hurt.vcol")
            if os.path.exists(out): os.unlink(out)
            r = run("archive", out, "pack", q); ok(r[0] >= 0 and r[0] < 100, "damaged %s %d ends well" % (kind, k), r)
    for nm, h in (("a.7z", b"7z\xbc\xaf\x27\x1c" + b"\0" * 40), ("a.rar", b"Rar!\x1a\x07" + b"\0" * 40), ("a.txt", b"just a text " * 60)): open(p(nm), "wb").write(h); r = run("archive", p("no.vcol"), "pack", p(nm)); ok(r[0] != 0 and not os.path.exists(p("no.vcol")), nm + " is refused", r)

def sqlite():
    # SQLite: what Python reads from the file, against what stands in ours
    def rows(db, table):
        r = run("query", db, 'SELECT * FROM "%s"' % table, "--json"); return r
    def base(name, page, enc, more=lambda c: None):
        f = p(name); c = sqlite3.connect(f); c.execute("PRAGMA page_size=%d" % page); c.execute("PRAGMA encoding='%s'" % enc)
        c.executescript("""CREATE TABLE people(id INTEGER PRIMARY KEY, name TEXT NOT NULL, height REAL, "odd ""name" INT, data BLOB, note DEFAULT 'x, )');
          CREATE TABLE words(w TEXT, n INT, z TEXT, PRIMARY KEY(n, w)) WITHOUT ROWID; CREATE TABLE late(a INT /* , b */, -- c
          b TEXT); CREATE INDEX i1 ON people(name); CREATE VIEW v1 AS SELECT name FROM people; CREATE TRIGGER t1 AFTER INSERT ON late BEGIN UPDATE late SET b='q'; END; CREATE TABLE auto(k INTEGER PRIMARY KEY AUTOINCREMENT, t VARCHAR(20)); CREATE TABLE empty_(q INT)""")
        c.executemany("INSERT INTO people VALUES(?,?,?,?,?,?)", [(k * 3 - 50, "N'\u00e4 \u4e2d\U0001F600 %d" % k, k if k % 2 else k / 7, None if k % 5 == 0 else (-1) ** k * k ** 5 * 97, bytes(random.randrange(256) for _ in range(k % 40)), "l\nine" * (k * 37 % 3000 if k % 50 == 0 else 1)) for k in range(1500)])
        c.executemany("INSERT INTO words VALUES(?,?,?)", [("w%d" % (k * 7919 % 3000), k % 11, "z" * (k % 300)) for k in range(3000)]); c.execute("INSERT INTO late VALUES(1,'first')"); c.execute("ALTER TABLE late ADD COLUMN c INT DEFAULT -7"); c.execute("ALTER TABLE late ADD COLUMN d TEXT DEFAULT 'it''s'"); c.execute("INSERT INTO late VALUES(2,'second',3,'d')")
        c.executemany("INSERT INTO auto(t) VALUES(?)", [("a",), ("b",)]); more(c); c.commit(); c.close(); return f
    for page, enc in ((512, "UTF-8"), (4096, "UTF-8"), (65536, "UTF-16le"), (1024, "UTF-16be")):
        nm = "s%d.db" % page; f = base(nm, page, enc); out = p("s%d.vcol" % page); r = run("import", f, out); ok(r[0] == 0, nm, r)
        if r[0]: continue
        c = sqlite3.connect(f)
        for t, key in (("people", "id"), ("words", "n, w"), ("late", "a"), ("auto", "k"), ("empty_", "q")):
            cur = c.execute('SELECT * FROM "%s" ORDER BY %s' % (t, key)); names = [x[0] for x in cur.description]; want = cur.fetchall()
            r = run("query", out, 'SELECT * FROM "%s" ORDER BY %s' % (t, key), "--json"); got = [json.loads(x) for x in r[1].decode().splitlines() if x.strip()] if r[0] == 0 else None
            ok(got is not None and len(got) == len(want), "%s %s: rows" % (nm, t), (r[0], r[2], len(want), got and len(got)))
            for a, b in zip(got or [], want):
                for k, v in zip(names, b):
                    g = a.get(k); same_ = isinstance(v, bytes) or g == v or (isinstance(v, float) and isinstance(g, (int, float)) and abs(g - v) <= 1e-12 * abs(v)) or (isinstance(v, int) and str(g) == str(v))
                    if not same_: ok(False, "%s %s.%s" % (nm, t, k), (g, v)); break
                else: continue
                break
        c.close()
    f = p("s4096.db"); raw = open(f, "rb").read(); w = sqlite3.connect(p("wal.db")); w.execute("PRAGMA journal_mode=WAL"); w.execute("CREATE TABLE a(b)"); w.execute("INSERT INTO a VALUES(1)"); w.commit(); r = run("import", p("wal.db"), p("wal.vcol")); ok(r[0] != 0 and "-wal" in r[2], "a file that is open is not read half", r); w.close(); r = run("import", p("wal.db"), p("wal.vcol")); ok(r[0] == 0, "closed it is read", r)
    for k in range(80):
        x = bytearray(raw)
        if k % 4 == 0: x = x[:random.randrange(100, len(x))]
        else:
            for _ in range(1 + k % 4): x[random.randrange(len(x)) if k % 2 else random.randrange(12000)] = random.randrange(256)
        open(p("hurt.db"), "wb").write(x); r = run("import", p("hurt.db"), p("hurt%d.vcol" % k)); ok(0 <= r[0] < 100, "a damaged database %d ends well" % k, r)
    ok(not [x for x in os.listdir(D) if ".sql-" in x], "no text is left behind")
if PART != "sqlite": archives()
if PART != "archives": sqlite()
shutil.rmtree(D); print("foreign: %d checks, %d failed" % (n, bad)); sys.exit(bad != 0)
