"""Names that data never get: Config.vcol and *.pkg.vcol. Every command that writes a file is given such a name, straight and through a link: python names.py PATH_OF_VCOL [WRAPPER ...]

What is looked at after every one of them: the same words, the end that says "the call is wrong", no byte changed and no file made. Works in a folder of its own below $TMPDIR."""
import hashlib, os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

VCOL, WRAP = os.path.abspath(sys.argv[1]), sys.argv[2:]
CONFIG = "Config.vcol is kept by Vcol for its own files. Take another name"
PACKAGE = "names ending in .pkg.vcol are for packages. Take another name"
MAGIC = b"volumetric columnar storage format"
WINDOWS = os.name == "nt"


def run(d, *args, data=b"", **env):
    r = subprocess.run([*WRAP, VCOL, *args], cwd=d, input=data, capture_output=True, timeout=300, env=dict(os.environ, **env))
    return r.returncode, r.stdout, r.stderr.decode("utf-8", "replace")


def good(d, *args, **kw):
    c, out, err = run(d, *args, **kw)
    assert c == 0, "vcol %s: %d %s" % (" ".join(args), c, err)
    return out


def state(d):
    s = {}
    for at, folders, files in os.walk(d):
        for f in folders: s[os.path.relpath(os.path.join(at, f), d) + "/"] = 0
        for f in files:
            p = os.path.join(at, f)
            if f.endswith((".lock", ".readers", ".rows")): continue      # of reading, not of the target
            s[os.path.relpath(p, d)] = os.readlink(p) if os.path.islink(p) else hashlib.sha256(open(p, "rb").read()).hexdigest()
    return s


def source(d):
    """one folder with everything that the commands need"""
    os.makedirs(os.path.join(d, "sub")); os.makedirs(os.path.join(d, "tree"))
    w = lambda n, t: open(os.path.join(d, n), "w").write(t)
    w("a.csv", "id,name\n1,Ann\n2,Bob\n3,Cy\n"); w("tree/x.txt", "hello"); w("s.secret", "ab" * 32); w("pw", "a long password 1\n")
    good(d, "import", "a.csv", "a.vcol"); good(d, "import", "a.csv", "safe.vcol"); good(d, "cp", "a.vcol", "safe.vcol", "--safe", "--force")
    good(d, "init", "db.vcol"); good(d, "sql", "db.vcol", "CREATE TABLE t (id int, name text); INSERT INTO t VALUES (1,'x'),(2,'y')")
    good(d, "db", "db.vcol", "create", "two"); good(d, "pack", "many.vcol", "p=a.vcol", "q=a.vcol")
    good(d, "archive", "arc.vcol", "pack", "tree"); good(d, "cp", "a.vcol", "v.vcol"); good(d, "ver", "v.vcol", "init")
    good(d, "partitions", "add", "s.ptn.lku", "t", "a.csv", "--rows", "2")
    good(d, "export", "db.vcol", "dump.sql", "--to", "postgres", "--db", "main")
    good(d, "fs", "f.vcol", "make"); good(d, "fs", "f.vcol", "put", "a.vcol", "/a.vcol")
    good(d, "seal", "a.vcol", "a.vcolx", "--secret-file", "s.secret"); good(d, "keygen", "me", "--pq"); good(d, "seal", "a.vcol", "b.vcolx", "--hide", "--password-file", "pw")


WRITES = [  # @: the target
    "import a.csv @", "import a.csv @ -t x", "import a.csv @ -t x --plain", "import dump.sql @", "export a.vcol @ --to vcol", "export a.vcol @ --to csv", "export a.vcol @ --to jsonl",
    "export a.vcol @ --to xlsx", "export db.vcol @ --to postgres --db main", "export db.vcol @ --to redis --db main", "export db.vcol @ --to mongo --db main", "cp a.vcol @", "cp a.vcol @ --safe", "cp a.vcol @ -c id", "cp a.vcol @ --force",
    "cp db.vcol @", "cp many.vcol @", "mv a.vcol @", "mv db.vcol @", "merge @ a.vcol a.vcol", "merge @ a.vcol --force", "init @", "cat a.vcol -o @", "cat a.vcol --csv -o @",
    "backup db.vcol @", "vacuum db.vcol @", "db db.vcol detach two @", "db db.vcol to-plain t @", "pack @ a.vcol", "pack @ a.vcol --force", "archive @ pack tree", "archive arc.vcol repack @",
    "archive arc.vcol cat x.txt -o @", "ver v.vcol export 1 @", "partitions export s.ptn.lku t @", "fs @ make", "fs f.vcol get /a.vcol @", "seal a.vcol @ --secret-file s.secret",
    "seal a.vcol @ --hide --password-file pw", "unseal a.vcolx @ --secret-file s.secret", "unseal b.vcolx @ --password-file pw", "repair a.vcol --fix --backup @", "get a.vcol -c name --row 0 -o @",
    "head db.vcol -t t -o @", "ls db.vcol -o @",
]
SQL = ["ATTACH '@' AS z", "BACKUP TO '@'", "VACUUM INTO '@'"]
TARGETS = [("Config.vcol", CONFIG), ("sub/Config.vcol", CONFIG), ("./sub/../Config.vcol", CONFIG), ("x.pkg.vcol", PACKAGE), ("sub/Config.pkg.vcol", PACKAGE), (".pkg.vcol", PACKAGE), ("x-1-of-3.pkg.vcol", PACKAGE)]
LINKS = [] if WINDOWS else [("l1.vcol", "Config.vcol", CONFIG), ("l2.vcol", "l3", CONFIG), ("l4.vcol", "sub/y.pkg.vcol", PACKAGE)]
FREE = ["config.vcol", "CONFIG.vcol", "Config.vcolx", "Config.vcol.vcol", "xConfig.vcol", "x.PKG.vcol", "xpkg.vcol", "x.pkg.vcolx", "x.pkg", "Config.vco"]


def writes(base):
    src = os.path.join(base, "src"); os.mkdir(src); source(src)
    bad, count = [], 0

    def one(job):
        k, cmd, target, words, link = job
        d = os.path.join(base, "w%d" % k); shutil.copytree(src, d, symlinks=True)
        if link:
            os.symlink(link, os.path.join(d, target))
            if link == "l3": os.symlink("sub/Config.vcol", os.path.join(d, "l3"))
        was = state(d)
        c, out, err = run(d, *[a.replace("@", target) for a in cmd.split()])
        now = state(d); shutil.rmtree(d)
        if (c != 2 and not ("repack" in cmd and link)) or (words not in err and not ("repack" in cmd and link)) or was != now:
            return "%s -> %s: ended with %d, %s%s" % (cmd, target, c, (err or out.decode("utf-8", "replace")).strip()[:200], "" if was == now else ", changed: " + str([x for x in set(was) | set(now) if was.get(x) != now.get(x)])[:200])

    jobs = []
    for n, cmd in enumerate(WRITES):      # each with some of the names, so that all names meet many commands
        for t in (TARGETS[n % 3], TARGETS[3 + n % 4]): jobs.append((cmd, *t, None))
        if LINKS: t, to, words = LINKS[n % 3]; jobs.append((cmd, t, words, to))
    with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as x:
        bad = [r for r in x.map(one, [(k, *j) for k, j in enumerate(jobs)]) if r]
    return len(jobs), bad


def sql(base):
    d = os.path.join(base, "sql"); os.mkdir(d); source(d); bad = []; was = state(d)
    for s in SQL:
        for t, words in TARGETS[:1] + TARGETS[3:4]:
            c, out, err = run(d, "sql", "db.vcol", s.replace("@", t))
            if c == 0 or [x for x in state(d) if x not in was]: bad.append("%s -> %s: %d %s" % (s, t, c, err.strip()[:200]))
    return len(SQL) * 2, bad


def free(base):
    d = os.path.join(base, "free"); os.mkdir(d); source(d); bad = []
    for t in FREE:
        for cmd in ("cp a.vcol %s", "mv %s sub/z.vcol"):
            c, out, err = run(d, *(cmd % t).split())
            if c: bad.append("%s: %d %s" % (cmd % t, c, err.strip()[:200]))
        if os.path.exists(os.path.join(d, "sub/z.vcol")): os.remove(os.path.join(d, "sub/z.vcol"))
    return 2 * len(FREE), bad


def head(kind):
    h = bytearray(open(os.path.join(BASE, "src", "a.vcol"), "rb").read())
    assert h[:len(MAGIC)] == MAGIC
    h[53] = kind
    return bytes(h)


READS = ["cat @", "head @", "wc @", "schema @", "grep Ann @", "sql @ SELECT~1", "export @ out.csv --to csv", "cp @ out.vcol", "merge out.vcol @ a.vcol"]
CHANGES = ["append @ a.csv", "set @ name=x --all", "rm @ -w id=1", "mv @ name title", "repair @ --fix --protect 5", "sql @ INSERT~INTO~t~VALUES~(5,'v')", "vacuum @", "restore @ --undo --yes", "seal @ --password-file pw", "import a.csv @ -t x",
           "paste @ a.csv"]


def old(base):
    """data that were called so before: another name is always possible; under .pkg.vcol they can be read; nothing changes them"""
    bad, n = [], 0
    for kind, src in (("plain", "a.vcol"), ("db", "db.vcol")):
        for name, words in (("Config.vcol", CONFIG), ("x.pkg.vcol", PACKAGE)):
            d = os.path.join(base, "old%d" % n); n += 1; shutil.copytree(os.path.join(base, "src"), d); os.rename(os.path.join(d, src), os.path.join(d, name))
            if src == "a.vcol": shutil.copy(os.path.join(d, "safe.vcol"), os.path.join(d, "a.vcol"))
            data = open(os.path.join(d, name), "rb").read()
            for at, cmd in enumerate(READS + CHANGES):
                reads = at < len(READS)
                if kind == "db" and cmd.split()[0] in ("cat", "head", "grep", "export", "merge", "schema", "cp", "append", "set", "rm", "paste"): cmd += " -t t"
                if kind == "db" and "name title" in cmd: cmd += " -t t"
                if (kind == "db" and cmd.startswith(("merge", "repair", "restore"))) or (kind == "plain" and "INSERT" in cmd) or (kind == "plain" and cmd.startswith("vacuum")): continue      # not for this kind
                if kind == "db": cmd = cmd.replace("grep Ann", "grep y")
                for o in ("out.csv", "out.vcol"):
                    if os.path.exists(os.path.join(d, o)): os.remove(os.path.join(d, o))
                c, out, err = run(d, *[a.replace("@", name).replace("~", " ") for a in cmd.split()])
                may = reads and words is PACKAGE
                if (c != 0) if may else (c == 0 or words not in err): bad.append("%s %s, %s: %d %s" % (kind, name, cmd, c, err.strip()[:200]))
                if open(os.path.join(d, name), "rb").read() != data: bad.append("%s %s, %s: it changed" % (kind, name, cmd)); break
            c, out, err = run(d, "mv", name, "ok.vcol")
            if c or open(os.path.join(d, "ok.vcol"), "rb").read() != data or os.path.exists(os.path.join(d, name)): bad.append("%s: mv: %d %s" % (name, c, err.strip()[:200]))
            elif run(d, "sql", "ok.vcol", "INSERT INTO t VALUES (9,'z')" if kind == "db" else "SELECT 1")[0]: bad.append("%s: after mv" % name)
    return n * (len(READS) + len(CHANGES) + 1), bad


def there(base):
    """a file of settings under another spelling, as Windows and macOS find it: known by its bytes"""
    d = os.path.join(base, "there"); shutil.copytree(os.path.join(base, "src"), d); bad = []; n = 0
    for name, kind, words in (("config.vcol", 4, CONFIG), ("X.PKG.VCOL", 5, PACKAGE), ("short~1.vco", 6, PACKAGE)):
        body = head(kind); open(os.path.join(d, name), "wb").write(body)
        for cmd in ("cp a.vcol @ --force", "merge @ a.vcol --force", "export a.vcol @ --to csv --force", "pack @ a.vcol --force"):
            n += 1; c, out, err = run(d, *[a.replace("@", name) for a in cmd.split()])
            if c != 2 or words not in err or open(os.path.join(d, name), "rb").read() != body: bad.append("%s %s: %d %s" % (cmd, name, c, err.strip()[:200]))
    return n, bad


def unpacks(base):
    """an archive gives such a name only to a file that is of this kind by its header, and lets nothing else take its place"""
    d = os.path.join(base, "unpack"); shutil.copytree(os.path.join(base, "src"), d); bad = []; n = 0
    t = os.path.join(d, "t"); os.makedirs(t + "/right"); os.makedirs(t + "/wrong"); os.makedirs(t + "/dir/x.pkg.vcol")
    put = lambda p, b: open(os.path.join(t, p), "wb").write(b)
    big = os.urandom(1 << 20) * 40                                # in pieces
    put("right/Config.vcol", head(4)); put("right/a.pkg.vcol", head(5)); put("right/b-1-of-2.pkg.vcol", head(6)); put("right/big.pkg.vcol", head(5) + big)
    put("wrong/Config.vcol", head(0)); put("wrong/a.pkg.vcol", head(4)); put("wrong/b.pkg.vcol", b"text"); put("wrong/big.pkg.vcol", b"x" + big); put("wrong/ok.txt", b"fine"); put("dir/x.pkg.vcol/in.txt", b"in")
    os.makedirs(t + "/c/pkg"); put("c/pkg/Config.vcol", head(5)); put("c/empty.pkg.vcol", b"")
    right = ["right/Config.vcol", "right/a.pkg.vcol", "right/b-1-of-2.pkg.vcol", "right/big.pkg.vcol", "wrong/ok.txt"]
    if not WINDOWS:
        os.symlink("../wrong/ok.txt", t + "/c/Config.vcol"); os.link(t + "/wrong/b.pkg.vcol", t + "/c/h.pkg.vcol"); os.link(t + "/right/a.pkg.vcol", t + "/c/same.pkg.vcol"); right.append("c/same.pkg.vcol")
        os.link(t + "/wrong/ok.txt", t + "/c/late.pkg.vcol")
    good(d, "archive", "k.vcol", "pack", "t"); want = {p: open(os.path.join(t, p), "rb").read() for p in right}
    for how in ([], ["--force"], ["--untrusted"], ["--untrusted", "--force"]):
        if "--untrusted" in how and not sys.platform.startswith("linux"): continue
        n += 1; o = os.path.join(d, "o%d" % n); c, out, err = run(d, "archive", "k.vcol", "unpack", o, *how)
        got = {os.path.relpath(os.path.join(a, f), o): open(os.path.join(a, f), "rb").read() for a, _, fs in os.walk(o) for f in fs}
        if got != want or c == 0 or CONFIG not in err + out.decode() or PACKAGE not in err + out.decode() or os.path.exists(o + "/dir/x.pkg.vcol"):
            bad.append("unpack %s: %d, missing %s, too much %s: %s" % (how, c, sorted(set(want) - set(got)), sorted(set(got) - set(want)), err[:300]))
        # once more over it: refused without --force, the same with it
        c, out, err = run(d, "archive", "k.vcol", "unpack", o, *how)
        if {p: open(os.path.join(o, p), "rb").read() for p in right} != want or [f for _, _, fs in os.walk(o) for f in fs if "new-" in f]: bad.append("unpack again %s: %d %s" % (how, c, err[:300]))
        # a file of settings is there under a name that the archive has for a text
        p = os.path.join(o, "wrong/ok.txt"); open(p, "wb").write(head(4))
        c, out, err = run(d, "archive", "k.vcol", "unpack", o, "wrong/ok.txt", *how)
        if open(p, "rb").read() != head(4): bad.append("unpack %s took the place of a Config.vcol" % how)
    return 3 * n, bad


BASE = tempfile.mkdtemp(prefix="names-")
total, wrong = 0, []
try:
    for f in (writes, sql, free, old, there, unpacks):
        if len(os.environ.get("ONLY", "")) and f.__name__ not in os.environ["ONLY"].split(",") and f is not writes: continue
        n, bad = f(BASE); total += n; wrong += bad
        print("%-8s %4d, %d wrong" % (f.__name__, n, len(bad)), flush=True)
        for b in bad: print("   ", b, flush=True)
finally:
    shutil.rmtree(BASE, ignore_errors=True)
print("names: %d checks, %d failed" % (total, len(wrong)))
sys.exit(1 if wrong else 0)
