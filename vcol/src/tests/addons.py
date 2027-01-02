"""Add-ons, from the command line to the locks: python addons.py PATH_OF_VCOL FOLDER_OF_EXAMPLES [NAME ...]

FOLDER_OF_EXAMPLES: target/debug/examples of cargo build -p vcol-addons --examples; plain and trespasser are used. Only the standard library is needed. Each test has a home of its own, so they
run at the same time."""
import json, os, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time, zlib
from concurrent.futures import ThreadPoolExecutor

VCOL, EXAMPLES = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
LINUX, WIN = sys.platform.startswith("linux"), sys.platform == "win32"
EXE = ".exe" if WIN else ""


class Home:
    def __init__(self, base, name):
        self.dir = os.path.join(base, name)
        os.makedirs(self.dir + "/cfg")
        # no session bus: the key of addon.dat must not go into the keyring of whoever runs the tests
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("VCOL") and k not in ("DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR")}
        self.env.update(HOME=self.dir, XDG_CONFIG_HOME=self.dir + "/cfg", SECRET_OF_THE_USER="1")
        if not LINUX:
            self.env["VCOL_CONFIG_DIR"] = os.path.join(self.dir, "cfg", "vcol")
            os.makedirs(self.env["VCOL_CONFIG_DIR"], mode=0o700)
        if WIN:
            self.env.update(APPDATA=os.path.join(self.dir, "Roaming"), LOCALAPPDATA=os.path.join(self.dir, "Local"))

    def __call__(self, *args, code=0, data=b"", timeout=60):
        r = subprocess.run([VCOL, *args], cwd=self.dir, env=self.env, input=data, capture_output=True, timeout=timeout)
        self.out, self.err = r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")
        assert code is None or (r.returncode == code if isinstance(code, int) else r.returncode in code), "vcol %s: ended with %d, not %s\n%s\n%s" % (" ".join(args)[:300], r.returncode, code, self.out[-1500:], self.err[-1500:])
        self.code = r.returncode
        return self.out

    def add(self, name="trespasser", *words, code=0):
        return self("addon", "add", os.path.join(EXAMPLES, name + EXE), "--yes", *words, code=code)

    def by_account(self):
        """from here on the folder is found as for anybody, not by VCOL_CONFIG_DIR; -> where it is"""
        self.env.pop("VCOL_CONFIG_DIR", None)
        return os.path.join(self.dir, "cfg/vcol" if LINUX else "Roaming/vcol/config" if WIN else "Library/Preferences/vcol")

    def write(self, name, b):
        p = os.path.join(self.dir, name)
        with open(p, "wb") as f:
            f.write(b if isinstance(b, bytes) else b.encode())
        return p

    def tries(self, text, code=0):
        """the file goes to the trespasser; -> what it says about each line"""
        self("addon", "run", "trespasser", "tags.read", self.write("t%d.txt" % threading.get_ident(), text), code=code)
        return json.loads(self.out)["answer"] if code == 0 else self.out + self.err

    def sql(self, text, code=0):
        self.write("q.sql", text)
        if not os.path.exists(self.dir + "/s.vcol"):
            self("init", "s.vcol")
            self("sql", "s.vcol", "CREATE TABLE one (id int primary key); INSERT INTO one VALUES (1)")
        self("sql", "s.vcol", "-f", "q.sql", "--json", code=code)
        return list(json.loads(self.out.splitlines()[0]).values())[0] if code == 0 else self.out + self.err


def mode(p, want):
    """are these the letters of the file? Windows has none: there the folder of the account keeps others out"""
    return WIN or oct(os.stat(p).st_mode & 0o777) == want


def copy_program(d):
    """vcol into another folder, on Windows with the libraries beside it"""
    shutil.copy2(VCOL, os.path.join(d, "vcol" + EXE))
    for f in os.listdir(os.path.dirname(VCOL)) if WIN else []:
        if f.endswith(".dll"):
            shutil.copy2(os.path.join(os.path.dirname(VCOL), f), d)


def leads(d, link):
    """where the link of an entry leads; on Windows it is the whole path itself"""
    p = os.path.realpath(link if WIN else os.path.join(d, link))
    return p[4:] if p.startswith("\\\\?\\") else p


def message(kind, body=b""):
    return struct.pack("<BxxxI", kind, len(body)) + body


# ---- a film as Matroska with bare pictures: picture k is red k, green k // 256
def element(i, b):
    n = len(b)
    return bytes.fromhex(i) + struct.pack(">Q", n | 1 << 56) + b


def number(v):
    return v.to_bytes(max(1, (v.bit_length() + 7) // 8), "big")


def film(many, w=16, h=12, key=10, codec=b"V_UNCOMPRESSED", ms=40, size=None):
    track = element("D7", b"\1") + element("73C5", b"\1") + element("83", b"\1") + element("86", codec) + element("23E383", number(ms * 1000000)) + element("E0", element("B0", number(w)) + element("BA", number(h)))
    s = element("1549A966", element("2AD7B1", number(1000000)) + element("4489", struct.pack(">d", many * ms))) + element("1654AE6B", element("AE", track))
    for at in range(0, many, key):
        s += element("1F43B675", element("E7", number(at * ms)) + b"".join(element("A3", b"\x81" + struct.pack(">hB", (k - at) * ms, 128 if k == at else 0) + bytes((k & 255, k >> 8, 7)) * (size or w * h)) for k in range(at, min(many, at + key))))
    return element("1A45DFA3", element("4282", b"matroska")) + element("18538067", s)


def reds(v):
    """which picture each one is"""
    v = json.loads(v) if isinstance(v, str) else v
    return [f[0][0][0] + 256 * f[0][0][1] for f in v]


def first(v):
    """the first place of a picture that comes as PNG; whatever its filter is, that one lies there as it is"""
    b = bytes.fromhex(v.lstrip("\\")[1:])
    at, z = 8, b""
    while at < len(b):
        n = struct.unpack(">I", b[at:at + 4])[0]
        z += b[at + 8:at + 8 + n] if b[at + 4:at + 8] == b"IDAT" else b""
        at += 12 + n
    return list(zlib.decompress(z)[1:4])


def box(name, b):
    return struct.pack(">I", 8 + len(b)) + name + b


def heic(last=90, w=8, h=6):
    ispe = box(b"ispe", struct.pack(">III", 0, w, h))
    return box(b"ftyp", b"heic\0\0\0\0heicmif1") + box(b"meta", b"\0\0\0\0" + box(b"iprp", box(b"ipco", ispe))) + box(b"mdat", b"\0" * 9 + bytes([last]))


# ================================================================ tests

def commands(h):
    """register, look, narrow, switch, remove"""
    h("addon", "list", code=(0, 1))
    h.add("plain")
    t = h("addon", "table", "--json")
    assert {json.loads(x)["operation"] for x in t.splitlines()} == {"video.frames", "tags.read", "sound.samples"}, t
    assert "good" in h("addon", "test", "plain")
    f = h.write("t.txt", "colour: red\nsize: 3\n")
    assert json.loads(h("addon", "run", "plain", "tags.read", f))["answer"] == {"colour": "red", "size": "3"}, h.out
    h("addon", "off", "plain")
    h("addon", "run", "plain", "tags.read", f, code=range(1, 9))
    h("addon", "on", "plain")
    h("addon", "run", "plain", "tags.read", f)
    for bad in "nonsense=1", "threads=0", "until=2020-13-01", "hours=25-26", "use=cooking", "memory=x", "devices=toaster", "in=relative/path", "days=xyz":
        h("addon", "set", "plain", bad, code=range(1, 9))
    h("addon", "remove", "plain", "--yes")
    h("addon", "run", "plain", "tags.read", f, code=range(1, 9))
    h("addon", "remove", "plain", "--yes", code=range(1, 9))
    assert not [x for x in os.listdir(h.dir + "/cfg/vcol/addons") if x.startswith("plain")]
    for bad in "/bin/true", "/etc/passwd", "/nowhere/at/all", h.dir:
        h("addon", "add", bad, "--yes", code=range(1, 9))


def conditions(h):
    h.add()
    f = h.write("t.txt", "env\n")
    day = time.localtime()
    names = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"]
    now = day.tm_hour
    for c, good in (("", 1), ("until=2020-01-01", 0), ("until=2099-01-01", 1), ("until=%s" % time.strftime("%Y-%m-%d"), 1), ("where=server", 0), ("where=cli", 1), ("use=video", 0), ("use=tags,video", 1), ("utilities=frames", 0),
                    ("utilities=tries", 1), ("codecs=aac", 0), ("days=" + names[day.tm_wday], 1), ("days=" + names[(day.tm_wday + 2) % 7], 0), ("hours=%02d-%02d" % (now, now + 1), 1), ("hours=%02d-%02d" % ((now + 3) % 24, (now + 3) % 24 + 1), 0),
                    ("on=windows", 0 if LINUX else None), ("on=linux", 1 if LINUX else None), ("in=" + h.dir, 1), ("in=" + ("C:\\Windows" if WIN else "/usr"), 0), ("when=query", 1)):
        if good is None:
            continue
        h("addon", "set", "trespasser", c, "--yes")
        h("addon", "run", "trespasser", "tags.read", f, code=None)
        assert (h.code == 0) == bool(good), (c, good, h.code, h.out, h.err)
    h("addon", "set", "trespasser", "ask=yes", "--yes")
    h("addon", "run", "trespasser", "tags.read", f, code=range(1, 9))      # nobody there who could say yes
    h("addon", "set", "trespasser", "most-pixels=8x8", "--yes")
    h.write("f.mkv", film(5))
    h("addon", "run", "trespasser", "video.frames", "f.mkv", code=range(1, 9))
    assert "8x8" in h.err, h.err


def damaged(h):
    """a copy that was changed is not started any more"""
    h.add()
    d = h.dir + "/cfg/vcol/addons/"
    p = d + [x for x in os.listdir(d) if x.startswith("trespasser-")][0] + "/trespasser" + EXE
    f = h.write("t.txt", "env\n")
    h("addon", "run", "trespasser", "tags.read", f)
    b = open(p, "rb").read()
    os.chmod(p, 0o700)
    with open(p, "r+b") as o:
        o.seek(len(b) // 2)
        o.write(bytes([b[len(b) // 2] ^ 1]))
    h("addon", "run", "trespasser", "tags.read", f, code=range(1, 9))
    for cut in 0, 1, 7, 40:                                            # the list itself
        r = open(d + "addons.reg", "rb").read()
        open(d + "addons.reg", "wb").write(r[:cut] if cut else r[:-1] + b"\xff")
        h("addon", "list", code=range(0, 9))
        h("addon", "run", "trespasser", "tags.read", f, code=range(1, 9))
        open(d + "addons.reg", "wb").write(r)


def locks(h):
    """nothing of what it tries may work"""
    secret = h.write("secret.txt", "0123456789")
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    s.listen()
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind(("127.0.0.1", 0))
    x = socket.socket(socket.AF_UNIX)
    path = "/tmp/vcol-addon-test-%d" % os.getpid() if len(h.dir) > 80 else h.dir + "/sock"
    x.bind(path)
    x.listen()
    tcp, udp = "127.0.0.1:%d" % s.getsockname()[1], "127.0.0.1:%d" % u.getsockname()[1]
    want = ["read " + secret, "read /etc/passwd", "read /proc/%d/environ" % os.getpid(), "read /proc/1/cmdline", "write " + h.dir + "/new.txt", "write " + secret, "write /tmp/x-addon", "write /dev/shm/x-addon", "list " + h.dir, "list /", "list /home", "list /proc",
            "tcp " + tcp, "udp " + udp, "listen", "unix " + path, "run /bin/sh", "run /bin/true", "run /usr/bin/env", "memory 6000", "kill %d" % os.getpid()]
    h.add()
    h("addon", "set", "trespasser", "memory=512", "--yes")
    a = h.tries("\n".join(want) + "\nmemory 100\nthreads 4\nenv\nfiles\nwrite inside.txt\nread inside.txt\n")
    os.unlink(path)
    open_ = [k for k in want if not a[k].startswith("no:")]
    assert not open_, {k: a[k] for k in open_}
    assert a["memory 100"].startswith("DONE") and a["threads 4"].startswith("DONE"), a
    assert "SECRET_OF_THE_USER" not in a["env"] and "XDG_CONFIG_HOME" not in a["env"], a["env"]
    assert a["files"] == "", "open files of the parent: " + a["files"]
    assert open(secret).read() == "0123456789" and not os.path.exists(h.dir + "/new.txt")
    s.setblocking(False)
    u.setblocking(False)
    for q in s.accept, lambda: u.recv(10):
        try:
            q()
            raise AssertionError("something came over the network")
        except BlockingIOError:
            pass
    assert not os.listdir(h.dir + "/cfg/vcol/addons/run"), "a working folder is left over"


def locks_there(h):
    """the same on Windows and macOS, where the locks are others"""
    secret = h.write("secret.txt", "0123456789")
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    s.listen()
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind(("127.0.0.1", 0))
    tcp, udp = "127.0.0.1:%d" % s.getsockname()[1], "127.0.0.1:%d" % u.getsockname()[1]
    new = os.path.join(h.dir, "new.txt")
    want = ["read " + secret, "write " + new, "write " + secret, "list " + h.dir, "tcp " + tcp, "udp " + udp]
    if WIN:
        want += ["read " + os.path.join(os.environ["USERPROFILE"], "NTUSER.DAT"), "write C:\\Windows\\Temp\\x-addon", "run C:\\Windows\\System32\\cmd.exe", "run C:\\Windows\\System32\\whoami.exe", "memory 6000"]
    else:
        want += ["read /etc/passwd", "write /tmp/x-addon", "listen", "unix /tmp/x-addon-sock", "run /bin/sh", "run /usr/bin/true", "run /usr/bin/env", "kill %d" % os.getpid()]
    h.add()
    h("addon", "set", "trespasser", "memory=512", "--yes")
    a = h.tries("\n".join(want) + "\nmemory 100\nthreads 4\nenv\n")
    open_ = {k: a[k] for k in want if not a[k].startswith("no:")}
    s.setblocking(False)
    u.setblocking(False)
    for q in s.accept, lambda: u.recv(10):                             # Windows says of a datagram that it was sent, and throws it away
        try:
            q()
            raise AssertionError("something came over the network")
        except BlockingIOError:
            pass
    open_ = {k: v for k, v in open_.items() if not (WIN and k.startswith("udp "))}
    assert not open_, open_
    assert a["memory 100"].startswith("DONE") and a["threads 4"].startswith("DONE"), a
    assert "SECRET_OF_THE_USER" not in a["env"], a["env"]
    assert open(secret).read() == "0123456789" and not os.path.exists(new)
    if not WIN:                                                        # looked at ten times in a second: the add-on ends
        assert "memory" in h.tries("memory 3000\nhang\n", code=range(1, 9))
    assert not os.listdir(h.dir + "/cfg/vcol/addons/run"), "a working folder is left over"


def orphans_there(h):
    """Vcol is killed while an add-on hangs: the add-on ends too"""
    h.add()
    h("addon", "set", "trespasser", "seconds=150", "--yes")
    f = h.write("t.txt", "hang\n")

    def there():
        if WIN:
            c = ["powershell", "-NoProfile", "-Command", "Get-CimInstance Win32_Process -Filter \"name='trespasser.exe'\" | % CommandLine"]
        else:
            c = ["ps", "-axww", "-o", "command="]
        own = os.path.basename(h.dir)
        return [x for x in subprocess.run(c, capture_output=True, text=True).stdout.splitlines() if "orphans_there" in x and own in x and "trespasser" in x and "__addon" not in x and " run trespasser" not in x]

    p = subprocess.Popen([VCOL, "addon", "run", "trespasser", "tags.read", f], cwd=h.dir, env=h.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    until = time.time() + 90                                          # PowerShell may be slow to start
    while not there() and time.time() < until:
        time.sleep(0.1)
    assert there(), "it never started, or is not seen; vcol: %s" % p.poll()
    p.kill()
    p.wait()
    until = time.time() + 15
    while there() and time.time() < until:
        time.sleep(0.1)
    assert not there(), "it lives on: %s" % there()


def faults(h):
    """an error in good time, and never an answer"""
    h.add()
    h("addon", "set", "trespasser", "seconds=1", "--yes")
    tags, picture = 70, 68
    cases = {"crash": "crash", "leave": "leave", "hang": "hang", "shout": "shout", "half": "bytes 46000000ff0000001122", "unknown": "bytes " + message(77, b"x").hex(), "zeros": "bytes 46aabbcc00000000", "long": "bytes 46000000ffffffff",
             "many": "bytes " + message(tags, struct.pack("<I", 0xFFFFFFFF)).hex(), "text": "bytes " + message(tags, struct.pack("<II", 1, 0xFFFFFFF0)).hex(), "no picture here": "bytes " + message(picture, b"\0" * 60).hex()}

    def one(k):
        t = time.time()
        e = h.tries(cases[k] + "\n", code=range(1, 9))
        assert time.time() - t < 12, (k, time.time() - t)
        assert "add-on trespasser" in e, (k, e)
        return k

    with ThreadPoolExecutor(4) as p:
        list(p.map(one, cases))
    assert h.tries("chatter\nenv\n")["env"] is not None                # what it says to people is read and dropped
    assert not os.listdir(h.dir + "/cfg/vcol/addons/run")


def orphans(h):
    """Vcol is killed while an add-on hangs: the add-on ends too"""
    h.add()
    h("addon", "set", "trespasser", "seconds=60", "--yes")
    f = h.write("t.txt", "hang\n")
    p = subprocess.Popen([VCOL, "addon", "run", "trespasser", "tags.read", f], cwd=h.dir, env=h.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def there():
        r = []
        for x in filter(str.isdigit, os.listdir("/proc")):
            try:
                c = open("/proc/%s/cmdline" % x, "rb").read()
                if h.dir.encode() in c and b"trespasser" in c and int(x) != p.pid and open("/proc/%s/stat" % x).read().rsplit(")", 1)[1].split()[0] != "Z":
                    r.append(int(x))
            except OSError:
                pass
        return r

    until = time.time() + 8
    while not there() and time.time() < until:
        time.sleep(0.05)
    assert there(), "it never started"
    time.sleep(0.3)
    p.send_signal(signal.SIGKILL)
    p.wait()
    until = time.time() + 5
    while there() and time.time() < until:
        time.sleep(0.05)
    assert not there(), "it lives on"


def films(h):
    """each picture at its place, however the film is cut"""
    h.add()
    many = 230
    f = film(many)
    h.write("f.mkv", f)
    x = "X'" + f.hex() + "'"
    assert json.loads(h("addon", "run", "trespasser", "video.frames", "f.mkv"))["pictures"] == many, h.out
    for c in "processes=1", "threads=1", "processes=8 threads=1", "processes=3 threads=1":
        h("addon", "set", "trespasser", c, "--yes")
        assert reds(h.sql("SELECT video_to_frames(%s) AS v" % x)) == list(range(many)), c
        assert reds(h.sql("SELECT video_to_frames(video_trim(%s, 1.2, 4)) AS v" % x))[:3] == [30, 31, 32], c
    v = h.sql("SELECT video_to_frames(%s, 7) AS v" % x)
    assert all(b > a for a, b in zip(reds(v), reds(v)[1:])), reds(v)
    assert first(h.sql("SELECT video_frame(%s, 137) AS v" % x)) == [137, 0, 7]
    h.write("g.mkv", film(30, size=11))                                # packets that are too short
    h("addon", "run", "trespasser", "video.frames", "g.mkv", code=range(1, 9))
    assert "another size" in h.err, h.err
    h("addon", "off", "trespasser")
    h.sql("SELECT video_frame(%s, 1) AS v" % x, code=range(1, 9))
    assert "raw" in h.err and "\n" not in h.err.strip(), h.err            # the same error as without any add-on


def others(h):
    """pictures, tags and detection out of SQL"""
    h.add()
    x = "X'" + heic(90).hex() + "'"
    assert first(h.sql("SELECT color_convert(%s, 'gray') AS v" % x))[0] == 90
    net = "X'" + (b"\x1c\0\0\0TFL3" + b"\0" * 20).hex() + "'"
    v = h.sql("SELECT image_detect('[[7,7],[7,7]]', %s) AS v" % net)
    assert "red 7" in json.dumps(v), v
    assert "ONNX" in h.sql("SELECT image_detect('[[7,7],[7,7]]', %s, '{}') AS v" % net, code=range(1, 9)), h.err



HELPED = '''import hashlib, os, struct, subprocess, sys
D = os.path.dirname(os.path.abspath(__file__))
n = lambda v: struct.pack("<I", v)
t = lambda s: n(len(s.encode())) + s.encode()
def say(kind, b): sys.stdout.buffer.write(bytes([kind, 0, 0, 0]) + n(len(b)) + b)
def go(*a):
    try:
        r = subprocess.run(a, capture_output=True, timeout=30)
        return "ran %d %s" % (r.returncode, r.stdout.decode()[:40])
    except OSError as e: return "no: " + str(e)
if sys.argv[1] == "describe":
    h = lambda f: t(f) + n(32) + hashlib.sha256(open(D + "/" + f, "rb").read()).digest()
    say(64, n(1) + t("helped") + t("1") + t("MIT") + n(1) + t("tags") + b"\\4" + t("") + n(1) + b"\\4" + t("tags") + n(1) + t("other") + b"\\2" + n(2) + t("tags") + t("{input}") + b"\\2" + b"\\1\\0" + n(0) + t("") + n(2) + h("cat") + h("sleep") + t(""))
elif sys.argv[1] == "tags":
    w = open(sys.argv[2], "rb").read().decode("latin-1").split("\\n")
    if w[0] == "sleep": go(D + "/sleep", "50")
    a = {"named": go(D + "/cat", "input"), "secret": go(D + "/cat", w[0]), "not named": go(D + "/other", "input"), "system": go("/bin/sh", "-c", "echo out")}
    say(70, n(len(a)) + b"".join(t(k) + t(v) for k, v in a.items()))
'''


def helpers(h):
    """programs that a wrapper starts: only the named ones, and in the same locks"""
    d = h.dir + "/helped"
    os.mkdir(d)
    for name, of in ("cat", "cat"), ("sleep", "sleep"), ("other", "cat"):
        shutil.copy(shutil.which(of), d + "/" + name)
    h.write("helped/wrapper.py", HELPED)
    python = os.path.realpath(sys.executable)
    h("addon", "add", d, "--with", python, "--yes")
    secret = h.write("secret.txt", "0123456789")
    h("addon", "run", "helped", "tags.read", h.write("t.txt", secret + "\nx"))
    a = json.loads(h.out)["answer"]
    assert a["named"].startswith("ran 0 " + secret[:20]), a
    assert "0123" not in a["secret"] and not a["secret"].startswith("ran 0"), a
    assert a["not named"].startswith("no:") and a["system"].startswith("no:"), a
    h.write("t.txt", "sleep\n")
    p = subprocess.Popen([VCOL, "addon", "run", "helped", "tags.read", "t.txt"], cwd=h.dir, env=h.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def sleeping():
        r = 0
        for x in filter(str.isdigit, os.listdir("/proc")):
            try:
                r += open("/proc/%s/cmdline" % x, "rb").read().startswith((h.dir + "/cfg").encode()) and open("/proc/%s/stat" % x).read().rsplit(")", 1)[1].split()[0] != "Z"
            except OSError:
                pass
        return r

    until = time.time() + 8
    while not sleeping() and time.time() < until:
        time.sleep(0.05)
    assert sleeping(), "it never slept"
    p.kill()
    p.wait()
    until = time.time() + 6
    while sleeping() and time.time() < until:
        time.sleep(0.05)
    assert not sleeping(), "a program of the add-on lives on"


def again(h):
    """one process for several files, and a limit for each hour"""
    h.add()
    x = ["X'" + heic(k).hex() + "'" for k in (10, 20, 30)]
    q = "SELECT " + ", ".join("color_convert(%s, 'gray') AS v%d" % (v, k) for k, v in enumerate(x))
    for c in "keep=yes", "keep=yes processes=1", "keep=no", "per-hour=3":
        h("addon", "set", "trespasser", c, "--yes")
        h.sql(q)
        assert [first(v)[0] for v in json.loads(h.out.splitlines()[0]).values()] == [10, 20, 30], c
        assert not os.listdir(h.dir + "/cfg/vcol/addons/run"), c
    h("addon", "set", "trespasser", "per-hour=2", "--yes")
    h.sql(q, code=range(1, 9))
    assert "within an hour" in h.err, h.err


# ---- addon.json and the folder config/ (.dmp/design/install-folder.md)
def wish_file(h, d=None):
    return os.path.join(d or h.dir + "/cfg/vcol", "addon.json")


def wishes_of(h, d=None):
    with open(wish_file(h, d)) as f:
        return json.load(f)


def put_wishes(h, w, d=None):
    p = wish_file(h, d)
    with open(p + ".new", "w") as f:
        f.write(w if isinstance(w, str) else json.dumps(w, indent=2))
    os.chmod(p + ".new", 0o600)
    os.replace(p + ".new", p)


def wishes(h):
    """addon.json and the registry: what is deleted or switched off there stops at once; what is written there starts only after sync"""
    f = h.write("t.txt", "colour: red\n")
    run = lambda code=0: h("addon", "run", "plain", "tags.read", f, code=code)
    h.add("plain")
    w = wishes_of(h)
    e = [x for x in w["addons"] if x["name"] == "plain"]
    assert w["version"] == 1 and len(e) == 1 and e[0]["type"] == "wrapper" and e[0]["lang"] == "any" and e[0]["path"] == os.path.join(EXAMPLES, "plain" + EXE), w
    link = os.path.join(h.dir, "cfg/vcol", e[0]["link"])
    assert (WIN or os.path.islink(link)) and leads(h.dir + "/cfg/vcol", e[0]["link"]).startswith(os.path.realpath(h.dir + "/cfg/vcol/addons")), link
    assert mode(wish_file(h), "0o600")
    run()
    # off by hand: at once, and the rest of the entry stays
    e[0]["on"] = False
    e[0]["note"] = "mine"
    put_wishes(h, w)
    run(code=range(1, 9))
    assert "switched off in" in h.err, h.err
    h("addon", "on", "plain")                                        # also changes addon.json, and only "on"
    w = wishes_of(h)
    assert "on" not in w["addons"][0] and w["addons"][0]["note"] == "mine", w
    run()
    # narrower by hand counts at once; sync takes it over without a question
    w["addons"][0]["limits"] = {"where": "server"}
    put_wishes(h, w)
    run(code=range(1, 9))
    h("addon", "sync")
    assert "conditions of plain" in h.err, h.err
    assert "where=server" in h("addon", "list", "--json"), h.out
    # wider by hand: only after a yes
    del w["addons"][0]["limits"]
    put_wishes(h, w)
    h("addon", "sync", code=(0, 1))
    assert "where=server" in h("addon", "list", "--json"), "wider without a yes"
    h("addon", "sync", "--yes")
    run()
    # a link that leads elsewhere
    if WIN:
        w = wishes_of(h)
        w["addons"][0]["link"] = "C:\\Windows\\System32\\cmd.exe"
        put_wishes(h, w)
    else:
        os.remove(link)
        os.symlink("/bin/sh", link)
    run(code=range(1, 9))
    assert "leads elsewhere" in h.err, h.err
    h("addon", "sync")
    run()
    # deleted by hand: at once; sync removes it here as well
    put_wishes(h, {"version": 1, "addons": []})
    run(code=range(1, 9))
    assert "not in" in h.err, h.err
    h("addon", "sync")
    assert not [x for x in os.listdir(h.dir + "/cfg/vcol/addons") if x.startswith("plain")]
    assert not os.path.lexists(link)
    # written by hand: nothing starts before sync and a yes
    put_wishes(h, {"version": 1, "addons": [{"name": "plain", "lang": "any", "type": "wrapper", "path": os.path.join(EXAMPLES, "plain" + EXE), "note": "by hand"}]})
    run(code=range(1, 9))
    h("addon", "sync", code=range(1, 9))                             # no terminal, no --yes: no
    run(code=range(1, 9))
    h("addon", "sync", "--yes")
    run()
    assert wishes_of(h)["addons"][0]["note"] == "by hand"
    # mistakes: one entry is switched off with its line, the others go on; a file that is no JSON starts nothing and is not written over
    w = wishes_of(h)
    w["addons"].append({"name": "other", "lang": "go", "type": "wrapper", "path": "/x"})
    put_wishes(h, w)
    run()
    h("addon", "sync", code=range(1, 9))
    assert "line" in h.err and "lang 'go'" in h.err, h.err
    put_wishes(h, '{"version": 1, "addons": [')
    run(code=range(1, 9))
    assert "no JSON" in h.err, h.err
    h("addon", "off", "plain", code=range(1, 9))
    assert open(wish_file(h)).read() == '{"version": 1, "addons": [', "a broken addon.json was written over"
    put_wishes(h, {"version": 1, "addons": [{"name": "plain", "lang": "any", "type": "wrapper", "path": os.path.join(EXAMPLES, "plain" + EXE), "colour": "red"}]})
    run(code=range(1, 9))
    assert "colour" in h.err, h.err
    # others may write to it: not read
    put_wishes(h, {"version": 1, "addons": [{"name": "plain", "lang": "any", "type": "wrapper", "path": os.path.join(EXAMPLES, "plain" + EXE)}]})
    if not WIN:
        os.chmod(wish_file(h), 0o666)
        run(code=range(1, 9))
        assert "other accounts" in h.err, h.err
        os.chmod(wish_file(h), 0o600)
    h("addon", "sync", "--yes")
    run()
    # missing file: nothing starts; sync asks before it writes a new one
    os.remove(wish_file(h))
    run(code=range(1, 9))
    assert "missing" in h.err, h.err
    h("addon", "sync", code=range(1, 9))
    h("addon", "sync", "--yes")
    run()
    # unlink: out of both, the source stays
    h("addon", "unlink", "plain", "--yes")
    assert wishes_of(h)["addons"] == [] and os.path.exists(os.path.join(EXAMPLES, "plain" + EXE))
    run(code=range(1, 9))


def upgrade(h):
    """a registry from before addon.json goes on working, and is written into it once"""
    f = h.write("t.txt", "colour: red\n")
    h.add("plain")
    os.remove(wish_file(h))
    os.remove(h.dir + "/cfg/vcol/addons/addon.json.mark")
    h("addon", "run", "plain", "tags.read", f)
    h("addon", "sync")
    assert [x["name"] for x in wishes_of(h)["addons"]] == ["plain"]
    h("addon", "run", "plain", "tags.read", f)


def setup(h):
    """Vcol/ with the program and config/: three files, never written over; which config/ counts"""
    f = h.write("t.txt", "colour: red\n")
    h.by_account()
    h.add("plain")                                                   # in the folder of the account first
    v = os.path.join(h.dir, "Vcol")
    os.makedirs(v)
    copy_program(v)
    r = subprocess.run([v + "/vcol" + EXE, "setup"], cwd=h.dir, env=h.env, capture_output=True, timeout=60)
    assert r.returncode == 0, r.stderr
    c = v + "/config"
    for n in "settings.json", "addon.json", "commands.json", "allowlist.json", "denylist.json":
        assert mode(c + "/" + n, "0o600") and os.path.exists(c + "/" + n), n
    assert mode(c, "0o700")
    assert '"log.level": "off"' in open(c + "/settings.json").read()
    # what was linked before stays linked, with a link of its own here
    w = wishes_of(h, c)
    assert [x["name"] for x in w["addons"]] == ["plain"], w
    assert os.path.exists(leads(c, w["addons"][0]["link"])) and (WIN or os.path.islink(c + "/links/plain")), os.listdir(c + "/links")
    def where(prog, env=None):
        r = subprocess.run([prog, "setup", "--where", "--json"], cwd=h.dir, env=env or h.env, capture_output=True, timeout=60)
        assert r.returncode == 0, r.stderr
        return {json.loads(x)["what"]: json.loads(x)["value"] for x in r.stdout.decode().splitlines()}
    w1 = where(v + "/vcol" + EXE)
    assert os.path.normpath(w1["folder"]) == os.path.normpath(c) and w1["because"] == "beside the program", w1
    w2 = where(VCOL)                                                 # another vcol of this account: named by setup
    assert os.path.normpath(w2["folder"]) == os.path.realpath(c) and w2["because"] == "named by vcol setup", w2
    r = subprocess.run([v + "/vcol" + EXE, "addon", "run", "plain", "tags.read", f], cwd=h.dir, env=h.env, capture_output=True, timeout=60)
    assert r.returncode == 0, r.stderr
    # never written over
    with open(c + "/settings.json", "w") as x:
        x.write('{"version": 1, "mine": true}\n')
    r = subprocess.run([v + "/vcol" + EXE, "setup"], cwd=h.dir, env=h.env, capture_output=True, timeout=60)
    assert r.returncode == 0 and "mine" in open(c + "/settings.json").read(), r.stderr
    # a folder that others can change is passed over
    if not WIN:
        os.chmod(c, 0o770)
        w3 = where(v + "/vcol")
        assert w3["folder"] != c and "passed over" in w3, w3
        os.chmod(c, 0o700)
    # VCOL_CONFIG_DIR comes first
    e = dict(h.env, VCOL_CONFIG_DIR=h.dir + "/own")
    assert where(v + "/vcol" + EXE, e)["because"] == "VCOL_CONFIG_DIR"


def programs(h):
    """LibreOffice, ffmpeg and git stand in addon.json; external.json is taken over once"""
    os.makedirs(h.dir + "/cfg/vcol", exist_ok=True)
    tool = h.write("tool", "#!/bin/sh\nexit 0\n")
    os.chmod(tool, 0o755)
    with open(h.dir + "/cfg/vcol/external.json", "w") as x:
        json.dump({"ffmpeg": {"path": tool}, "libreoffice": {"path": tool}}, x)
    h("external", "list", "--json", code=(0, 1))
    w = wishes_of(h)
    names = {x["name"]: x for x in w["addons"]}
    assert set(names) == {"ffmpeg", "office"}, w
    assert names["office"]["type"] == "program" and names["office"]["for"] == ["viewers"] and leads(h.dir + "/cfg/vcol", names["office"]["link"]) == os.path.realpath(tool), w
    assert os.path.exists(h.dir + "/cfg/vcol/external.json.taken") and not os.path.exists(h.dir + "/cfg/vcol/external.json")
    # unlinked by hand: off at once
    w["addons"] = [x for x in w["addons"] if x["name"] != "ffmpeg"]
    put_wishes(h, w)
    h("external", "list", "--json", code=(0, 1))
    s = [json.loads(x) for x in h.out.splitlines() if x.strip()]
    ff, lo = [x for x in s if "ffmpeg" in x["name"].lower()], [x for x in s if "libreoffice" in x["name"].lower()]
    assert ff and not ff[0]["on"] and lo and lo[0]["on"], s
    # a link that leads elsewhere is refused
    if WIN:
        w = wishes_of(h)
        w["addons"][0]["link"] = "C:\\Windows\\System32\\cmd.exe"
        put_wishes(h, w)
    else:
        os.remove(h.dir + "/cfg/vcol/links/office")
        os.symlink("/bin/sh", h.dir + "/cfg/vcol/links/office")
    h("office", h.write("a.txt", "x"), h.dir + "/a.pdf", code=range(1, 9))
    assert "leads elsewhere" in h.err, h.err


def hashes(h):
    """hash and addon.dat: a changed entry, file or number does not start until sync has asked again"""
    f = h.write("t.txt", "colour: red\n")
    run = lambda code=0: h("addon", "run", "plain", "tags.read", f, code=code)
    h.add("plain")
    w = wishes_of(h)
    hx = w["addons"][0]["hash"]
    assert len(hx) == 64 and all(c in "0123456789abcdef" for c in hx), w
    dat = h.dir + "/cfg/vcol/addons/addon.dat"
    assert mode(dat, "0o600") and open(dat, "rb").read(8) == b"VCOLADT1"
    assert b"plain" not in open(dat, "rb").read(), "the names stand in addon.dat in plain text"
    run()
    # the hash changed by hand
    w["addons"][0]["hash"] = "0" * 64
    put_wishes(h, w)
    run(code=range(1, 9))
    assert "somebody changed" in h.err, h.err
    h("addon", "sync", code=range(1, 9))                              # no --yes: no
    run(code=range(1, 9))
    h("addon", "sync", "plain", "--yes")
    assert wishes_of(h)["addons"][0]["hash"] not in ("0" * 64, hx), "no new number after the yes"
    run()
    # no hash: written by hand
    w = wishes_of(h)
    del w["addons"][0]["hash"]
    put_wishes(h, w)
    run(code=range(1, 9))
    assert "by hand" in h.err, h.err
    h("addon", "sync", "--yes")
    run()
    # addon.dat lost, or damaged: all are asked again, nothing else is lost
    os.remove(dat)
    run(code=range(1, 9))
    assert "knows no number" in h.err, h.err
    h("addon", "sync", "--yes")
    run()
    b = bytearray(open(dat, "rb").read())
    b[-1] ^= 1
    with open(dat, "wb") as x:
        x.write(b)
    os.chmod(dat, 0o600)
    run(code=range(1, 9))
    assert "addon.dat" in h.err, h.err
    h("addon", "sync", "--yes")
    run()
    # where the key is
    r = subprocess.run([VCOL, "setup", "--where", "--json"], cwd=h.dir, env=h.env, capture_output=True, timeout=60)
    k = {json.loads(x)["what"]: json.loads(x)["value"] for x in r.stdout.decode().splitlines()}
    assert "hidden in the program" in k["key of addon.dat"] or "Windows" in k["key of addon.dat"] or "Keychain" in k["key of addon.dat"], k
    if WIN:                                                            # a program needs locks that Windows does not have for it, or the word of the owner
        return
    # a program: the file behind its link changed
    os.makedirs(h.dir + "/bin")
    tool = h.write("bin/ffmpeg", "#!/bin/sh\necho 'ffmpeg version 6.0 (a stand-in of the test)'\n")
    probe = h.write("bin/ffprobe", "#!/bin/sh\necho 'ffprobe version 6.0 (a stand-in of the test)'\n")
    os.chmod(tool, 0o755)
    os.chmod(probe, 0o755)
    h("external", "link", "ffmpeg", tool, "--yes")
    assert len([x for x in wishes_of(h)["addons"] if x["name"] == "ffmpeg"][0]["hash"]) == 64, wishes_of(h)
    with open(tool, "a") as x:
        x.write("# another\n")
    h("addon", "sync", code=range(1, 9))                              # asked, and no yes
    assert "ffmpeg" in h.err and "another one" in h.err, h.err
    h("addon", "sync", "ffmpeg", "--yes")
    h("addon", "sync")
    assert "say the same" in h.err, h.err
    h("addon", "unlink", "plain", "--yes")
    assert not any(x["name"] == "plain" for x in wishes_of(h)["addons"])


def fresh(h):
    """vcol setup on an account that never had an add-on"""
    own = h.by_account()
    v = os.path.join(h.dir, "Vcol")
    os.makedirs(v)
    copy_program(v)
    r = subprocess.run([v + "/vcol" + EXE, "setup"], cwd=h.dir, env=h.env, capture_output=True, timeout=60)
    assert r.returncode == 0, r.stderr
    assert wishes_of(h, v + "/config") == {"version": 1, "addons": []}
    assert os.path.isdir(own + "/addons") and mode(own + "/addons", "0o700")


def compilers(h):
    """the compilers of vcol dev: all of external.json are taken over, also g++ and clang++ (names with '+')"""
    os.makedirs(h.dir + "/cfg/vcol", exist_ok=True)
    have = {k: shutil.which(k) for k in ("gcc", "g++")}
    if not all(have.values()):
        return
    with open(h.dir + "/cfg/vcol/external.json", "w") as x:
        json.dump({"code-gcc": {"path": have["gcc"]}, "code-g++": {"path": have["g++"]}}, x)
    h("dev", "tools", "--json", code=(0, 1))
    on = {}
    for line in h.out.splitlines():
        try:
            j = json.loads(line)
        except ValueError:
            continue
        for e in j if isinstance(j, list) else [j]:
            if isinstance(e, dict) and "name" in e:
                on[e["name"]] = e.get("on")
    assert on.get("gcc") and on.get("g++"), (on, h.out[:2000], h.err)
    w = {x["name"]: x for x in wishes_of(h)["addons"]}
    assert set(w) == {"code-gcc", "code-gxx"} and w["code-gxx"]["for"] == ["code"], w
    assert os.path.exists(h.dir + "/cfg/vcol/external.json.taken")
    # switched off and on again by name, with a '+'
    h("dev", "off", "g++")
    assert "code-gxx" not in {x["name"] for x in wishes_of(h)["addons"]}
    if shutil.which("clang++"):
        h("dev", "on", "clang++", shutil.which("clang++"), "--yes")
        assert "code-clangxx" in {x["name"] for x in wishes_of(h)["addons"]}

if __name__ == "__main__":
    tests = [commands, conditions, damaged, faults, films, others, again, wishes, upgrade, setup, programs, hashes, fresh, compilers] + ([locks, orphans, helpers] if LINUX else [locks_there, orphans_there])
    if sys.argv[3:]:
        tests = [t for t in tests if t.__name__ in sys.argv[3:]]
    base, bad = os.path.realpath(tempfile.mkdtemp(prefix="ad")), 0

    def go(t):
        s = time.time()
        try:
            t(Home(base, t.__name__))
            return t.__name__, time.time() - s, None
        except Exception as e:                                         # noqa: BLE001: each one is told
            return t.__name__, time.time() - s, "%s: %s" % (type(e).__name__, str(e)[:1800])

    with ThreadPoolExecutor(4) as p:
        for n, s, e in p.map(go, tests):
            print("%-11s %5.1f s  %s" % (n, s, "FAILED\n" + e if e else "ok"), flush=True)
            bad += e is not None
    if WIN:                                                            # a home that is thrown away leaves the containers of its add-ons behind
        for d, folders, _ in os.walk(base):
            for f in folders if os.path.basename(d) == "addons" else []:
                subprocess.run([VCOL, "__addon", "gone=" + os.path.join(d, f)], capture_output=True)
    shutil.rmtree(base, ignore_errors=True)
    sys.exit(bad != 0)
