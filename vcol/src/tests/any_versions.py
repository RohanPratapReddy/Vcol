"""Versions of files that are no Vcol files, with the program as a person uses it: python3 any_versions.py PROGRAM [FOLDER]
Every kind of file comes back byte for byte; the file itself is only changed by `back`; killed at any moment, everything kept is whole."""
import hashlib, io, json, os, random, shutil, signal, subprocess, sys, tempfile, threading, time, zipfile

VCOL = os.path.abspath(sys.argv[1])
WIN = os.name == "nt"
TOP = tempfile.mkdtemp(prefix="any-", dir=sys.argv[2] if len(sys.argv) > 2 else None)
ENV = dict(os.environ, VCOL_CONFIG_DIR=os.path.join(TOP, "conf"), VCOL_STATE_DIR=os.path.join(TOP, "state"))
count = wrong = 0


def check(ok, what, more=""):
    global count, wrong
    count += 1
    if not ok:
        wrong += 1
        print("WRONG", what, str(more)[:600], flush=True)
    return ok


def ver(f, *a):
    r = subprocess.run([VCOL, "ver", f, *map(str, a)], capture_output=True, env=ENV, stdin=subprocess.DEVNULL, timeout=300)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def good(f, *a):
    r = ver(f, *a)
    check(r[0] == 0, ("ver", os.path.basename(f), a), r)
    return r[1]


def js(f, *a):
    r = ver(f, *a, "--json")
    try:
        return json.loads(r[1])
    except ValueError:
        check(False, ("json", a), r)
        return {}


def put(f, b):
    with open(f, "wb") as o:
        o.write(b)


def read(f):
    with open(f, "rb") as i:
        return i.read()


def docx(text):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", "<Types/>")
        z.writestr("word/document.xml", "<w:document>" + "".join("<w:p>%s %d</w:p>" % (text, k) for k in range(3000)) + "</w:document>")
    return b.getvalue()


rnd = random.Random(7)
here = os.path.join(TOP, "My files")
os.mkdir(here)
kinds = {
    "Letter.docx": [docx("Dear Anna"), docx("Dear Anna, dear Ben"), docx("")],
    "Sheet.xlsx": [docx("1;2;3"), docx("1;2;4")],
    "paper.pdf": [b"%PDF-1.4\n" + rnd.randbytes(50000), b"%PDF-1.4\n" + rnd.randbytes(50001)],
    "photo.JPG": [b"\xff\xd8\xff\xe0" + rnd.randbytes(90000)] * 1 + [b"\xff\xd8\xff\xe1" + rnd.randbytes(90000)],
    "notes.txt": [b"one\ntwo\n", b"one\r\n2\r\n", b"", b"again"],
    "data.csv": [b"a,b\n1,2\n", b"a,b\n1,3\n"],
    "all.zip": [docx("zip")[:-3], rnd.randbytes(3)],
    "README": [b"x", b"xy"],
    "empty": [b"", b"no longer", b""],
    "Brief an Jörg 😀.odt": [docx("Grüße"), docx("Gruß")],
    "a.b.c": [b"\0" * 100000, b"\0" * 100001],
}
# the same size, and a time in the same second, or the very same time: the content decides
for step in (1000000, 900000000, 0):
    f = os.path.join(TOP, "Same %d.txt" % step)
    put(f, b"Monday"); os.utime(f, ns=(10 ** 18 + 100000000, 10 ** 18 + 100000000))
    good(f, "init"); check(ver(f, "status")[0] == 0, ("same size", step, "unchanged"))
    put(f, b"Friday"); os.utime(f, ns=(10 ** 18 + 100000000 + step, 10 ** 18 + 100000000 + step))
    check(ver(f, "status")[0] == 1, ("same size", step, "changed"))
f = os.path.join(TOP, "large"); b = os.urandom(17 << 20)               # a large one goes by size and time, and says so
put(f, b); os.utime(f, (1e9, 1e9)); good(f, "init")
check(js(f, "status").get("by_time") is True and "not read" in ver(f, "status")[1], "a large file is not read")
put(f, b[::-1]); os.utime(f, (1e9 + 1, 1e9 + 1))
r = js(f, "status"); check(r["changed"] and "by_time" not in r, "another time: it is read", r)
known = os.path.join(TOP, "state", "versions.list")
check(os.path.exists(known) and sum(l.rstrip("\n").endswith("Same 0.txt") for l in open(known, encoding="utf-8")) == 1, "the list of files with versions")
for name, states in kinds.items():
    f = os.path.join(here, name)
    put(f, states[0])
    os.utime(f, (1e9, 1e9))
    was = os.stat(f)
    good(f, "init", "-m", "first")
    for k, b in enumerate(states[1:], 2):
        check(ver(f, "status")[0] == 0, (name, "unchanged"))
        put(f, b)
        check(ver(f, "status")[0] == 1, (name, "changed"))
        good(f, "commit", "-m", "state %d" % k)
        check(read(f) == b, (name, "the file is as it was"))
    l = js(f, "log")
    check([v["version"] for v in l] == list(range(len(states), 0, -1)), (name, "log"), l)
    check([v["sha256"] for v in l] == [hashlib.sha256(b).hexdigest() for b in states[::-1]] and [v["size"] for v in l] == [len(b) for b in states[::-1]], (name, "sums"), l)
    for k, b in enumerate(states, 1):
        out = os.path.join(TOP, "out")
        good(f, "export", k, out, "-f")
        check(read(out) == b, (name, k, "byte for byte"))
    if not WIN:
        good(f, "export", 1, out, "-f")
        check(int(os.stat(out).st_mtime) == 10 ** 9, (name, "its old time"))
    put(f, b"not kept yet " + name.encode())
    good(f, "back", 1)
    check(read(f) == states[0], (name, "back"))
    l = js(f, "log")
    check(len(l) == len(states) + 2 and l[1]["size"] == len(b"not kept yet " + name.encode()), (name, "what was there is kept first"), l)
    good(f, "verify")
    check(ver(f, "commit")[0] == 1, (name, "nothing to keep"))
    check(sorted(x for x in os.listdir(f + ".kept") if x.startswith("new") or ".back-" in x or "view" in x) == [], (name, "no leftovers"), os.listdir(f + ".kept"))
check(len([x for x in os.listdir(here) if not x.endswith(".kept")]) == len(kinds), "nothing else beside the files", os.listdir(here))

# the same name with and without an ending, and beside a real Vcol file
t = os.path.join(here, "twins")
subprocess.run([VCOL, "init", t + ".vcol"], env=ENV, capture_output=True)
subprocess.run([VCOL, "sql", t + ".vcol", "CREATE TABLE t (a INTEGER); INSERT INTO t VALUES (1)"], env=ENV, capture_output=True)
put(t, b"a file without an ending")
check(ver(t, "status")[0] == 4, "no versions yet")
good(t + ".vcol", "init")
check(ver(t, "status")[0] == 4, "those of twins.vcol are not its own")
good(t, "init")
check("rows" in js(t + ".vcol", "log")[0] and js(t, "log")[0]["size"] == 24, "both apart")
check(os.path.isdir(t + ".versions") and not os.path.exists(t + ".vcol.kept"), "a Vcol file as ever")

# words
f = os.path.join(here, "Letter.docx")
for w, a in (("merge", ["x"]), ("branch", ["x"]), ("tables", []), ("stash", []), ("squash", ["1..2"])):
    r = ver(f, w, *a)
    check(r[0] not in (0, 1) and "without tables" in r[2], ("refused", w), r)
put(os.path.join(TOP, "x.dvcol"), b"x")
check("belongs to" in ver(os.path.join(TOP, "x.dvcol"), "init")[2], "what belongs to other data")
r = ver(f, "compare", 1, 2)
check(r[0] == 1 and "before" in r[1] and "after" in r[1], "compare", r)
check(ver(f, "compare", 1, 1)[0] == 0, "the same")
check(ver(f, "init")[0] not in (0, 1), "init twice")
check(ver(os.path.join(here, "nothing.txt"), "init")[0] == 4, "no file")
check(ver(here, "init")[0] not in (0, 1) and not os.path.exists(here + ".kept"), "a folder is no file")

# the changed lines of texts: what is said, done to the one, gives the other
lt = os.path.join(here, "lines.txt")
put(lt, b"Dear Ben,\nsee you on Monday\nAnna")
good(lt, "init")
put(lt, b"Dear Ben,\nsee you on Friday\nAnna")
r = ver(lt, "compare", 1)
check(r[0] == 1 and "- see you on Monday" in r[1] and "+ see you on Friday" in r[1] and "line 2" in r[1] and "Anna" not in r[1], "changed lines", r)
for turn in range(40):
    x = [str(rnd.randrange(6)) for _ in range(rnd.randrange(40))] if turn < 34 else [str(rnd.randrange(900)) for _ in range(rnd.randrange(900, 3000))]
    y = [z for z in x if rnd.random() > .1] + ["end"]
    for _ in range(rnd.randrange(5)):
        y.insert(rnd.randrange(len(y) + 1), "new %d" % rnd.randrange(9))
    put(lt, "".join(z + "\n" for z in x).encode())
    ver(lt, "commit")
    put(lt, "".join(z + "\n" for z in y).encode())
    j = js(lt, "compare", js(lt, "log")[0]["version"])
    made, at, ok = [], 0, True
    for c in j["lines"]:
        made += x[at:c["before"] - 1]
        ok &= len(made) == c["after"] - 1 and x[c["before"] - 1:c["before"] - 1 + len(c["out"])] == c["out"] and len(c["in"]) == c["in_lines"]
        made += c["in"]
        at = c["before"] - 1 + len(c["out"])
    check(ok and made + x[at:] == y, ("lines", turn), j)
r = ver(f, "compare", 1, 2)
check("different" in r[1] and "sha256" not in r[1], "no text", r)

# marks, dropping
good(f, "label", "sent", 1)
good(f, "keep", 2)
for k, why in ((1, "label"), (2, "keep"), (js(f, "log")[0]["version"], "newest")):
    r = ver(f, "drop", k, "--yes")
    check(r[0] not in (0, 1) and why in r[2], ("drop", why), r)
size = os.path.getsize(f + ".kept/store.vcol")
good(f, "drop", 3, "--yes")
check(ver(f, "export", 3, out, "-f")[0] == 4, "dropped")
good(f, "verify")
good(f, "export", "sent", out, "-f")
check(read(out) == kinds["Letter.docx"][0], "by its label")

# many states of one file, small changes in a large one: cheap, and whole
b = bytearray(rnd.randbytes(6000000))
g = os.path.join(here, "large.bin")
put(g, b)
good(g, "init")
old = {1: bytes(b)}
for k in range(2, 14):
    at = rnd.randrange(len(b))
    b[at:at + rnd.randrange(50)] = rnd.randbytes(rnd.randrange(2000))
    put(g, b)
    good(g, "commit")
    old[k] = bytes(b)
size = os.path.getsize(g + ".kept/store.vcol")
check(size < 9000000, "equal stretches are kept once", size)
for k in rnd.sample(sorted(old), 6):
    good(g, "export", k, out, "-f")
    check(read(out) == old[k], ("large", k))
print("  13 states of 6 MB in %.1f MB" % (size / 1e6))

# another name: the versions stay, are found, and come along
h = os.path.join(here, "new name.bin")
os.rename(g, h)
r = ver(g, "status")
check(r[0] == 4 and "another name" in r[2], "a clear sentence", r)
check(ver(h, "follow", "Letter.docx")[0] not in (0, 1), "that one is still there")
good(h, "follow", "large.bin")
good(h, "verify")
check(len(js(h, "log")) == 13 and not os.path.exists(g + ".kept"), "follow")
moved = os.path.join(TOP, "moved")
os.rename(here, moved)
here = moved
f, h = os.path.join(here, "Letter.docx"), os.path.join(here, "new name.bin")
good(h, "status")
good(f, "verify")
os.remove(f)
good(f, "back", 1)
check(read(f) == kinds["Letter.docx"][0], "a deleted file comes back")

# the list is lost
n = js(f, "log")
os.remove(f + ".kept/list.ver.lku")
check(ver(f, "status")[0] == 4 and "rebuild" in ver(f, "init")[2], "lost")
good(f, "rebuild")
m = js(f, "log")
check([(v["version"], v["sha256"], v["note"], v["time"]) for v in m] == [(v["version"], v["sha256"], v["note"], v["time"]) for v in n if not v["removed"]], "rebuilt", (m, n))
good(f, "verify")

# read-only, no right to write in the folder
if not WIN and os.geteuid():
    good(f, "commit") if ver(f, "status")[0] else None
    os.chmod(f, 0o444)
    x = read(f)
    r = ver(f, "back", 2)
    check(r[0] == 7 and "read-only" in r[2] and read(f) == x, "read-only", r)
    os.chmod(f, 0o640)
    good(f, "back", 2)
    check(os.stat(f).st_mode & 0o777 == 0o640, "its rights stay")
    d = os.path.join(here, "closed")
    os.mkdir(d)
    put(d + "/a.txt", b"a")
    os.chmod(d, 0o555)
    r = ver(d + "/a.txt", "init")
    check(r[0] not in (0, 1) and r[2].strip(), "a folder without the right", r)
    os.chmod(d, 0o755)
    check(os.listdir(d) == ["a.txt"], "nothing is left there")
    os.symlink(f, os.path.join(here, "link.docx"))
    k = os.path.join(here, "link.docx")
    good(k, "init")
    put(f, b"through the link")
    good(k, "back", 1)
    check(os.path.islink(k) and read(f) == kinds["Letter.docx"][1], "a link stays a link")

# Windows: open in another program. Word lets others read, and nobody write or take its place
if WIN:
    import ctypes
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateFileW.restype = ctypes.c_void_p
    k32.CloseHandle.argtypes = [ctypes.c_void_p]
    o = os.path.join(here, "open.docx")
    put(o, b"first")
    good(o, "init")
    put(o, b"second")
    good(o, "commit")
    for share, what in ((1, "others may read"), (0, "for itself alone"), (3, "others may write"), (7, "others may do everything")):
        h_ = k32.CreateFileW(o, 0xC0000000, share, None, 3, 0, None)
        check(h_ not in (None, ctypes.c_void_p(-1).value), ("opened", what))
        r = ver(o, "status")
        check(r[0] == 0 if share & 1 and share != 1 else r[0] in (0, 7), (what, "status"), r)
        r = ver(o, "back", 1)
        print("  open, %s: back says %d %s" % (what, r[0], r[2].strip().split(": ", 1)[-1][:160]))
        check(r[0] == 0 or ("open in another program" in r[2] or "another program has it open" in r[2]), (what, "back"), r)
        k32.CloseHandle(h_)
        check(read(o) == (b"second" if r[0] else b"first"), (what, "whole"))
        put(o, b"second")
        good(o, "commit") if ver(o, "status")[0] else None
    subprocess.run(["attrib", "+R", o], check=True)
    r = ver(o, "back", 1)
    check(r[0] == 7 and "read-only" in r[2] and read(o) == b"second", "read-only", r)
    subprocess.run(["attrib", "-R", o], check=True)
    good(o, "verify")

# somebody writes it while it is kept
w = os.path.join(here, "busy.log")
put(w, b"0" * 1000000)
stop = threading.Event()


def writer():
    while not stop.is_set():
        with open(w, "ab") as o:
            o.write(b"line\n" * 100)
        time.sleep(0.002)


t = threading.Thread(target=writer)
t.start()
r = ver(w, "init")
stop.set()
t.join()
check(r[0] == 0 or (r[0] == 5 and "being written" in r[2]), "being written", r)
if r[0]:
    check(not os.path.exists(w + ".kept"), "nothing is left of it", os.path.exists(w + ".kept") and os.listdir(w + ".kept"))
    good(w, "init")
good(w, "verify")

# two at once
p = os.path.join(here, "two.txt")
put(p, b"0")
good(p, "init")
put(p, b"1")
a = [subprocess.Popen([VCOL, "ver", p, "commit", "-m", str(k)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV) for k in range(6)]
check(sorted(x.wait() for x in a) == [0, 1, 1, 1, 1, 1], "six at once: one version", [x.returncode for x in a])

# killed at any moment: the file and what was kept are whole, and the next one works
q = os.path.join(here, "killed.bin")
state = {1: rnd.randbytes(3000000)}
put(q, state[1])
good(q, "init")
alive = 0
for turn in range(25):
    now = state[max(state)][:-1000] + rnd.randbytes(1500)
    put(q, now)
    a = ("commit",) if turn % 3 else ("back", 1, "--yes")
    if turn % 3 == 0:
        check(ver(q, "commit")[0] == 0, "before going back")
        state = {v["version"]: None for v in js(q, "log")}
    c = subprocess.Popen([VCOL, "ver", q, *map(str, a)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV)
    time.sleep(rnd.random() * 0.12)
    c.kill()
    alive += c.wait() == 0
    x = read(q)
    check(x == now or hashlib.sha256(x).hexdigest() == js(q, "log")[-1]["sha256"], ("killed", turn, "the file is whole"))
    r = ver(q, "verify")
    check(r[0] == 0, ("killed", turn, "verify"), r)
    state = {1: state.get(1) or b"", max(v["version"] for v in js(q, "log")) + 1: now}
    check(ver(q, "commit")[0] in (0, 1) and ver(q, "status")[0] == 0, ("killed", turn, "goes on"))
good(q, "clean")
good(q, "verify")
check(not [x for x in os.listdir(here) if ".back-" in x or ".next-" in x], "nothing in the person's folder", os.listdir(here))
print("  killed 25 times, %d had finished before" % alive)

print("any_versions: %d checks, %d wrong" % (count, wrong))
if not wrong:
    shutil.rmtree(TOP, ignore_errors=True)
sys.exit(1 if wrong else 0)
