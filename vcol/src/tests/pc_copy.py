#!/usr/bin/env python3
"""vcol pc copy: between drives, archives and Vcol file systems (utils/pc/copy.c). Only in a folder of its own.

    python3 pc_copy.py VCOL [FOLDER] [FILES] [KILLS]

FILES: how many small files go there and back (default 2000; the full test: 20000). KILLS: how often a copy is killed (default 25; the full test: 500)."""
import hashlib, json, os, random, shutil, stat, subprocess, sys, tempfile, time

VCOL = os.path.abspath(sys.argv[1])
TOP = os.path.realpath(tempfile.mkdtemp(prefix="pcc-", dir=sys.argv[2] if len(sys.argv) > 2 else None))
os.environ.update(VCOL_CONFIG_DIR=os.path.join(TOP, "conf"), VCOL_STATE_DIR=os.path.join(TOP, "state"))      # what others leave behind is tidied there, not here
MANY = int(sys.argv[3]) if len(sys.argv) > 3 else 2000
KILLS = int(sys.argv[4]) if len(sys.argv) > 4 else 25
WIN, MAC = os.name == "nt", sys.platform == "darwin"
ok = bad = 0
random.seed(7)


def check(yes, what, more=""):
    global ok, bad
    ok += bool(yes)
    if not yes:
        bad += 1
        print("NO", what, str(more)[:900])


def at(*a):
    return os.path.join(TOP, *a)


def vcol(*a, good=True):
    r = subprocess.run([VCOL, *a], capture_output=True, text=True, encoding="utf-8", timeout=900)
    if good is not None:
        check((r.returncode == 0) == good, " ".join(a)[:200], r.stdout + r.stderr)
    return r


def copy(*a, good=True):
    r = vcol("pc", "copy", *a, "--json", good=good)
    try:
        return json.loads(r.stdout)
    except ValueError:
        return {"error": r.stderr}


def put(name, data=b"x", when=None):
    p = at(name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data)
    if when:
        os.utime(p, (when, when))
    return p


def tree(top, times=True):
    """every name with its kind, bytes and time"""
    out = {}
    for d, ds, fs in os.walk(top):
        for n in ds + fs:
            p = os.path.join(d, n)
            s = os.lstat(p)
            rel = os.path.relpath(p, top)
            if stat.S_ISLNK(s.st_mode):
                out[rel] = ("link", os.readlink(p))
            elif stat.S_ISDIR(s.st_mode):
                out[rel] = ("folder", int(s.st_mtime) if times else 0)
            else:
                with open(p, "rb") as f:
                    out[rel] = ("file", hashlib.sha256(f.read()).hexdigest(), s.st_size, int(s.st_mtime) if times else 0)
    return out


def same(a, b, what, times=True):
    x, y = tree(a, times), tree(b, times)
    check(x == y, what, [(k, x.get(k), y.get(k)) for k in sorted(set(x) | set(y)) if x.get(k) != y.get(k)][:5])


def parts(top):
    return [n for d, _, fs in os.walk(top) for n in fs if ".vcol.part-" in n]


try:
    # ---- a small folder with odd things in it
    T = 1600000000
    put("src/a.txt", b"hello", T); put("src/sub/b.bin", os.urandom(300000), T + 10); put("src/sub/deep/c", b"", T + 20)
    put("src/z\u00e4h \U0001F600.txt", b"names", T); put("src/big.bin", os.urandom(9 << 20), T)
    linked = True
    try:
        os.symlink("a.txt", at("src/way")); os.symlink("sub", at("src/waydir"), target_is_directory=True); os.symlink("nowhere", at("src/dead"))
    except OSError:
        linked = False
    if not WIN:
        os.chmod(at("src/a.txt"), 0o640); put("src/run.sh", b"#!/bin/sh\n", T); os.chmod(at("src/run.sh"), 0o755)
        os.link(at("src/sub/b.bin"), at("src/twin.bin"))
        with open(put("src/holes", b"", None), "r+b") as f:
            f.truncate(20 << 20); f.seek(10 << 20); f.write(b"middle")
        os.utime(at("src/holes"), (T, T))
    os.makedirs(at("src/empty"))
    for d in ("sub/deep", "sub", "empty", ""):
        os.utime(at("src", d), (T + 99, T + 99))
    nfiles = sum(1 for v in tree(at("src")).values() if v[0] == "file")

    # ---- drive to drive
    os.makedirs(at("to"))
    r = copy(at("src"), at("to"))
    check(r["files"] == nfiles and r["compared"] >= nfiles - (not WIN) and r["left"] == 0 and r["notes"] == [], "copy", r)
    same(at("src"), at("to/src"), "drive to drive")
    check(parts(TOP) == [], "no leftovers")
    if not WIN:
        check(stat.S_IMODE(os.stat(at("to/src/a.txt")).st_mode) == 0o640 and stat.S_IMODE(os.stat(at("to/src/run.sh")).st_mode) == 0o755, "rights")
        check(os.stat(at("to/src/twin.bin")).st_ino == os.stat(at("to/src/sub/b.bin")).st_ino, "two names stay one file")
        if not MAC:
            check(os.stat(at("to/src/holes")).st_blocks * 512 < 2 << 20, "holes stay holes", os.stat(at("to/src/holes")).st_blocks)

    # ---- what is there already
    put("to/src/a.txt", b"mine", T + 500)
    r = copy(at("src"), at("to"))
    check(r["files"] == 0 and r["left"] == nfiles + 3 * linked and open(at("to/src/a.txt"), "rb").read() == b"mine", "leave", r)
    check("src/a.txt" in r["left_names"], "what stays is named", r)
    r = copy(at("src"), at("to"), "--there", "newer")
    check(r["files"] == 0 and "src/a.txt" in r["left_names"], "newer: nothing is", r)
    r = copy(at("src/a.txt"), at("to/src"), "--there", "both")
    check(open(at("to/src/a (2).txt"), "rb").read() == b"hello" and open(at("to/src/a.txt"), "rb").read() == b"mine", "both", r)
    r = copy(at("src/a.txt"), at("to/src"), "--there", "replace")
    check(open(at("to/src/a.txt"), "rb").read() == b"hello", "replace", r)
    put("src/a.txt", b"newer", T + 1000)
    r = copy(at("src"), at("to"), "--there", "newer")
    check(r["files"] == 1 and open(at("to/src/a.txt"), "rb").read() == b"newer", "newer", r)
    r = copy(at("src/a.txt"), at("src"), "--there", "replace")
    check(r["left"] == 1 and open(at("src/a.txt"), "rb").read() == b"newer", "onto itself", r)
    r = copy(at("src/a.txt"), at("src"), "--there", "both")
    check(open(at("src/a (2).txt"), "rb").read() == b"newer", "a second one beside it", r)
    os.unlink(at("src/a (2).txt"))
    e = copy(at("src"), at("src/sub"), good=False)
    check("into itself" in e.get("error", "") and os.listdir(at("src/sub")).count("src") == 0, "into itself", e)
    put("clash/src", b"a file")
    r = copy(at("src"), at("clash"), good=True)
    check(r["left"] == 1 and open(at("clash/src"), "rb").read() == b"a file", "a file where a folder goes", r)
    r = copy(at("src"), at("clash"), "--there", "replace", good=False)
    check(any("a file with this name" in x["error"] for x in r["notes"]) and os.path.isfile(at("clash/src")), "never a folder over a file", r)
    r = copy(at("src"), at("clash"), "--there", "both", good=False)
    check(any("a file with this name" in x["error"] for x in r["notes"]) and os.listdir(at("clash")) == ["src"], "no folder gets another name by itself", r)
    put("soon/f", b"one"); put("soon/g", b"one"); os.makedirs(at("o3")); base = 1600000000 * 10 ** 9 + 500000000       # changed right after the copy
    for n in "fg":
        os.utime(at("soon", n), ns=(base, base))
    copy(at("soon"), at("o3")); put("soon/f", b"longer"); put("soon/g", b"two")
    for n in "fg":
        os.utime(at("soon", n), ns=(base + 300000000, base + 300000000))
    r = copy(at("soon"), at("o3"), "--there", "newer"); check(r["files"] == 2, "newer by 0.3 s", r)
    r = copy(at("soon"), at("o3"), "--there", "newer"); check(r["files"] == 0, "and then no more", r)
    here = os.getcwd(); os.chdir(TOP)                                 # names that depend on where one stands
    os.makedirs("rel"); r = copy("src/a.txt", "rel"); check(open("rel/a.txt", "rb").read() == open("src/a.txt", "rb").read(), "short names", r)
    os.chdir("rel"); r = copy("../src/sub", "."); check(os.path.exists("sub/b.bin"), "and ..", r)
    for w in (("ls", "."), ("ls", "sub"), ("size", "sub"), ("info", "a.txt"), ("ls", "..")):
        x = subprocess.run([VCOL, "pc", *w], capture_output=True); check(x.returncode == 0, ("pc", w), x.stderr)
    os.chdir(here)
    if WIN:
        os.chmod(at("rel/a.txt"), stat.S_IREAD); r = copy(at("src/a.txt"), at("rel"), "--there", "replace", good=False)
        check(r["notes"][0]["error"] == "the file that is there is read-only", "read-only", r); os.chmod(at("rel/a.txt"), stat.S_IWRITE)
    put("self/in/x", b"1"); r = copy(at("self/in"), at("self"), "--there", "both")
    check(os.listdir(at("self")) == ["in"], "nor one that is copied onto itself", r)
    os.utime(at("src"), (T + 99, T + 99))

    if not WIN:                                                       # what cannot be copied is named, and the rest comes
        os.mkfifo(at("odd_pipe")); put("odd/no", b"1"); put("odd/yes", b"2"); os.chmod(at("odd/no"), 0); os.rename(at("odd_pipe"), at("odd/pipe"))
        os.makedirs(at("o"))
        root = os.geteuid() == 0
        r = copy(at("odd"), at("o"), good=False)
        check(os.listdir(at("o/odd")).count("yes") == 1 and len(r["notes"]) == (1 if root else 2), "pipe and a file without rights", r)
        os.makedirs(at("outside")); os.symlink(at("outside"), at("to/trap"))
        r = copy(at("src/a.txt"), at("to"), "--there", "replace"); put("lk/trap/evil", b"1")
        r = copy(at("lk/trap"), at("to"), "--there", "replace", good=False)
        check(os.listdir(at("outside")) == [], "nothing is written through a link", r)

    # ---- file system and archive, there and back
    vcol("fs", at("office.vcol"), "make")
    vcol("archive", at("box.vcol"), "pack", at("clash"))
    os.makedirs(at("tiny")); put("tiny/x", b"thirty bytes of text, so to say"); vcol("archive", at("tiny.vcol"), "pack", at("tiny")); vcol("archive", at("tiny.vcol"), "test")
    check(os.path.getsize(at("tiny.vcol")) < 20000, "a small archive is small", os.path.getsize(at("tiny.vcol")))
    for f in ("office.vcol", "box.vcol"):
        r = copy(at("src"), at(f), "--inside", "/papers/2026")
        check(r["files"] == nfiles and r["compared"] >= nfiles - (not WIN) and r["notes"] == [], "into " + f, r)
        back = "back-" + f
        os.makedirs(at(back))
        r = copy("--from", at(f), "/papers/2026/src", at(back))
        check(r["files"] == nfiles and r["notes"] == [], "out of " + f, r)
        same(at("src"), at(back, "src"), "there and back: " + f)
        r = copy(at("src"), at(f), "--inside", "/papers/2026")
        check(r["files"] == 0 and r["left"] == nfiles + 3 * linked, "once more: " + f, r)
        put("src/a.txt", b"third " + f.encode(), T + 5000)
        r = copy(at("src"), at(f), "--inside", "papers/2026/", "--there", "newer")
        check(r["files"] == 1, "newer into " + f, r)
        r = copy("--from", at(f), "/papers/2026/src/a.txt", at(back), "--no-compare")
        check(r["compared"] == 0 and open(at(back, "a.txt"), "rb").read() == b"third " + f.encode(), "one file out of " + f, r)
        put("src/a.txt", b"newer", T + 1000); os.utime(at("src"), (T + 99, T + 99))
    vcol("fs", at("office.vcol"), "check"); vcol("archive", at("box.vcol"), "test")
    if not WIN:
        check(stat.S_IMODE(os.stat(at("back-office.vcol/src/run.sh")).st_mode) == 0o755 and stat.S_IMODE(os.stat(at("back-box.vcol/src/run.sh")).st_mode) == 0o755, "rights there and back")
        check(os.stat(at("back-office.vcol/src/twin.bin")).st_ino == os.stat(at("back-office.vcol/src/sub/b.bin")).st_ino, "two names, there and back")
    r = copy("--from", at("office.vcol"), "/papers", at("box.vcol"), good=False)
    check("one of the two sides" in r.get("error", ""), "Vcol to Vcol is refused", r)
    shutil.copy(at("office.vcol"), at("src/office.vcol")); r = copy(at("src"), at("src/office.vcol"), good=False)
    check(any("copied into" in x["error"] for x in r["notes"]), "a file is not copied into itself", r); os.unlink(at("src/office.vcol"))
    for x in (".data",):
        shutil.rmtree(at("src/office.vcol" + x), ignore_errors=True)

    # ---- marks and attributes
    if sys.platform == "linux":
        try:
            os.setxattr(at("src/a.txt"), "user.xdg.origin.url", b"https://example.org/"); marks = True
        except OSError:
            marks = False
        if marks:
            os.makedirs(at("m")); copy(at("src/a.txt"), at("m"))
            check(os.getxattr(at("m/a.txt"), "user.xdg.origin.url") == b"https://example.org/", "the mark goes along")
            copy(at("src/a.txt"), at("office.vcol"), "--inside", "/m"); os.makedirs(at("m2")); copy("--from", at("office.vcol"), "/m/a.txt", at("m2"))
            check(os.getxattr(at("m2/a.txt"), "user.xdg.origin.url") == b"https://example.org/", "also through a file system")
    if WIN:
        with open(at("src/a.txt") + ":Zone.Identifier", "w") as f:
            f.write("[ZoneTransfer]\r\nZoneId=3\r\n")
        os.makedirs(at("m")); copy(at("src/a.txt"), at("m"))
        check("ZoneId=3" in open(at("m/a.txt") + ":Zone.Identifier").read(), "the mark goes along")
        copy(at("src/a.txt"), at("office.vcol"), "--inside", "/m"); os.makedirs(at("m2")); copy("--from", at("office.vcol"), "/m/a.txt", at("m2"))
        check("ZoneId=3" in open(at("m2/a.txt") + ":Zone.Identifier").read(), "also through a file system")

    # ---- a data file takes along what belongs to it
    put("t.csv", b"a,b\n1,2\n3,4\n"); vcol("import", at("t.csv"), at("d/shop.vcol")) if os.makedirs(at("d")) is None else None
    vcol("ver", at("d/shop.vcol"), "init"); os.makedirs(at("d2"))
    r = copy(at("d/shop.vcol"), at("d2"))
    check(vcol("cat", at("d2/shop.vcol")).stdout == vcol("cat", at("d/shop.vcol")).stdout, "the table")
    vcol("ver", at("d2/shop.vcol"), "verify")

    # ---- commits that stand only in the log beside the file go along; a name that only looks like ours is a file as any other
    os.makedirs(at("w-open")); os.makedirs(at("w-killed")); put("w/notes.lock", b"mine"); put("w/old.vcol.readers", b"mine too")
    vcol("init", at("w/base.vcol")); vcol("sql", at("w/base.vcol"), "CREATE TABLE t (id INT)"); vcol("db", at("w/base.vcol"), "wal", "on")
    with open(at("w.out"), "wb") as out:
        p = subprocess.Popen([VCOL, "shell", at("w/base.vcol")], stdin=subprocess.PIPE, stdout=out, stderr=out)
        p.stdin.write(b"".join(b"INSERT INTO t VALUES (%d);\n" % k for k in range(60))); p.stdin.flush()
        until = time.time() + 30
        while open(at("w.out"), "rb").read().count(b"1 row") < 60 and time.time() < until:
            time.sleep(0.005)
        r = copy(at("w"), at("w-open"))
        check(r.get("files") == 3 and not r.get("notes"), "while it is open", r)
        p.kill(); p.wait()
    r = copy(at("w"), at("w-killed"))
    check(r.get("files") == 3 and not r.get("notes"), "after its program was killed", r)
    for d in ("w-open", "w-killed"):
        d = at(d, "w")
        check(sorted(os.listdir(d)) == ["base.vcol", "notes.lock", "old.vcol.readers"], "what came along", os.listdir(d))
        n = vcol("sql", os.path.join(d, "base.vcol"), "SELECT count(*) AS n FROM t").stdout
        check("60" in n.split(), "all commits are in the copy", n)

    # ---- many files, there and back
    for k in range(MANY):
        put("many/%02d/%d.txt" % (k % 50, k), (b"%d " % k) * random.randint(0, 700), T + k)
    for a, b in ((["many"], "m-drive"),):
        os.makedirs(at(b)); t = time.time(); r = copy(at("many"), at(b)); print("   drive to drive: %d files, %.1f s" % (r.get("files", 0), time.time() - t)); same(at("many"), at(b, "many"), "many: drive")
    for f in ("office.vcol", "box.vcol"):
        t = time.time(); r = copy(at("many"), at(f)); print("   into %s: %.1f s" % (f, time.time() - t)); check(r["files"] == MANY and r["compared"] == MANY, "many into " + f, r)
        os.makedirs(at("m-" + f)); t = time.time(); r = copy("--from", at(f), "/many", at("m-" + f)); print("   out of %s: %.1f s" % (f, time.time() - t)); same(at("many"), at("m-" + f, "many"), "many: " + f)

    # ---- killed at any moment: never half a file under a real name
    for k in range(40):
        put("kill/%d.bin" % k, os.urandom(random.choice((10, 5000, 400000, 3 << 20))), T + k)
    want, left = tree(at("kill")), 0
    t = time.time(); copy(at("kill"), at("o2")) if os.makedirs(at("o2")) is None else None; full = time.time() - t
    vcol("fs", at("kill.vcol"), "make"); half = []
    for k in range(KILLS):
        way = k % 3
        if way == 2:
            a = ["--from", at("office.vcol"), "/many"]; d = at("k2")
        else:
            a = [at("kill")]; d = at("k%d" % way)
        shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
        p = subprocess.Popen([VCOL, "pc", "copy", *a, at("kill.vcol") if way == 1 else d, *(["--inside", "/k%d" % k] if way == 1 else [])], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(random.uniform(0, full * 1.1)); p.kill(); p.wait()
        if way == 1:
            vcol("pc", "copy", "--from", at("kill.vcol"), "/k%d" % k, d, good=None); d = os.path.join(d, "k%d" % k)
        got = tree(d)
        for n, v in got.items():
            if v[0] != "file":
                continue
            if ".vcol.part-" in n or ".vcol-part-" in n:
                left += 1; continue
            s = want.get(os.path.relpath(n, "kill") if n.startswith("kill") else n) if way != 2 else None
            if way == 2:
                with open(at("many", os.path.relpath(n, "many")), "rb") as f:
                    s = ("file", hashlib.sha256(f.read()).hexdigest(), v[2], v[3])
            if not s or s[1] != v[1]:
                half.append((k, n))
    check(not half, "killed %d times" % KILLS, half[:5])
    copy(at("src/a.txt"), at("o2"))                                   # the next start removes what was left
    check(parts(TOP) == [], "the next start tidies up (%d were left)" % left, parts(TOP)[:5])
    vcol("fs", at("kill.vcol"), "check")
finally:
    shutil.rmtree(TOP, ignore_errors=True)
print("pc_copy: %d checks, %d wrong" % (ok + bad, bad))
sys.exit(bad > 0)
