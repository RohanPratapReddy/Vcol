"""Servers in the database app: app_net.py PROGRAM [NAME ...]. A real `vcol net serve`, the service of the app, a page written in Python (app.py), and between the two a wire that can be cut."""
import json, os, random, re, signal, socket, subprocess, sys, tempfile, threading, time
import app
from app import *

VCOL = app.VCOL
SERVERS, SERVER, ENDED = 25, 26, 28
TRY, ADD, ALTER, REMOVE, CONNECT, LEAVE, KEYGEN = range(1, 8)
OFF, COMES, READY, LOST, REFUSED, LOCKED = range(6)


def free():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def until(f, most=20):
    t = time.monotonic()
    while True:
        x = f()
        if x:
            return x
        assert time.monotonic() - t < most, "it did not happen"
        time.sleep(0.02)


class Wire:                              # what comes in goes to the server, until it is cut. rate: bytes in a second, 0: as fast as it can. hold: nothing comes back any more, as if the answer were lost
    def __init__(self, to):
        self.to, self.open, self.hold, self.pairs, self.rate = to, True, False, [], 0
        self.sent = 0                    # bytes to the server
        self.most = None                 # after so many bytes to the page the connection breaks
        self.s = socket.create_server(("127.0.0.1", 0), backlog=64)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                a = self.s.accept()[0]
            except OSError:
                return
            if not self.open:
                a.close()
                continue
            try:
                b = socket.create_connection(("127.0.0.1", self.to), 5)
                b.settimeout(None)
            except OSError:
                a.close()
                continue
            for x in (a, b):
                x.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.pairs.append((a, b))
            threading.Thread(target=self.pump, args=(a, b, False), daemon=True).start()
            threading.Thread(target=self.pump, args=(b, a, True), daemon=True).start()

    def pump(self, a, b, back):
        left = self.most if back else None
        try:
            while True:
                k = a.recv(1 << 16)
                if not k:
                    break
                if not back:
                    self.sent += len(k)
                if self.rate:
                    time.sleep(len(k) / self.rate)
                if back and self.hold:
                    continue
                if left is not None and len(k) >= left:
                    b.sendall(k[:left])
                    break
                b.sendall(k)
                left = left and left - len(k)
        except OSError:
            pass
        for x in (a, b):
            try:
                x.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def cut(self, stay=False):
        self.open, self.hold = not stay, False
        for a, b in self.pairs:
            for x in (a, b):
                try:
                    x.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
        self.pairs = []


class Store:                             # net serve with a folder of its own
    def __init__(self, d, clients, root="store", key="server"):
        self.d, self.root, self.port = d, os.path.join(d, root), free()
        os.makedirs(self.root, exist_ok=True)
        self.clients = os.path.join(d, "clients.txt")
        self.allow(clients)
        self.args = [VCOL, "net", "serve", self.root, "--key", os.path.join(d, key + ".key"), "--clients", self.clients, "--listen", "127.0.0.1:%d" % self.port]
        self.start()

    def allow(self, lines):
        with open(self.clients + "~", "w") as f:
            f.write(lines)
        os.chmod(self.clients + "~", 0o644)
        os.replace(self.clients + "~", self.clients)

    def start(self):
        self.p = subprocess.Popen(self.args, stderr=subprocess.PIPE, text=True, env={**os.environ, "VCOL_STATE_DIR": os.path.join(self.d, "state")}, **GROUP)
        begun.append(self.p)
        self.said = [self.p.stderr.readline()]
        assert "ready" in self.said[0], self.said[0] + self.p.stderr.read()
        self.t = threading.Thread(target=lambda: self.said.extend(self.p.stderr), daemon=True)
        self.t.start()

    def end(self, how=signal.SIGINT):
        stop(self.p, how)
        self.p.wait(60)
        self.t.join(10)
        said = "".join(self.said)
        assert "Sanitizer" not in said and (how == KILL or self.p.returncode in (0, 9, 130)), "%d %s" % (self.p.returncode, said[-3000:])


def keygen(d, *names):
    out = {}
    for n in names:
        r = subprocess.run([VCOL, "keygen", os.path.join(d, n), "--pq"], capture_output=True, text=True)
        assert not r.returncode, r.stderr
        out[n] = re.findall("[0-9a-f]{64}", r.stdout)[-1]
    return out


def far(b):                              # one server, as the page sees it
    o = {f: v.decode() if isinstance(v, bytes) else v for f, v in read(b)}
    return dict(no=o[1], name=o[2], address=o.get(3), hidden=o.get(4, 0), key=o.get(5), state=o.get(6, 0), rights=o.get(7, ""), text=o.get(8, ""), used=zag(o.get(9, 0)), retry=o.get(10, 0), key_id=o.get(12), fp=o.get(13))


class Far(Page):                         # a page whose files are on a server
    at = None

    def servers(self):
        w = one(self.ask(SERVERS)[-1], 22)
        return [far(v) for f, v in read(w) if f == 1], [{f: x for f, x in read(v)} for k, v in read(w) if k == 2]

    def state(self):
        return next(x for x in self.servers()[0] if x["no"] == self.at)

    def server(self, do, no=0, **kw):
        at = dict(name=3, address=4, key=5, password=6, peer=7)
        a = self.ask(SERVER, (1, do), *([(2, no)] if no else []), *[(at[k], v) for k, v in kw.items()])
        return json.loads(one(one(a[-1], 10), 2, b"null") or b"null")

    def list(self, path=""):
        return sorted(one(x, 1).decode() for f, x in read(one(self.ask(LIST, (1, 1000 + self.at), (2, path))[0], 4)) if f == 1)

    def open(self, path, **kw):
        if self.at is None:
            return super().open(path, **kw)
        self.file = one(one(self.ask(OPEN, (1, 1000 + self.at), (2, path), *([(3, 1)] if kw.get("create") else []))[0], 5), 1)
        return self.file


def world(d, rights="rwu", idle=30):     # a server, the app, a page that knows it, and the wire between them
    mine, conf = os.path.join(d, "mine"), os.path.join(d, "conf")
    os.makedirs(mine, exist_ok=True)
    fp = keygen(d, "server", "other")
    fp.update(keygen(mine, "me"))
    t = Store(d, "%s %s\n" % (fp["me"], rights))
    w = Wire(t.port)
    s = Service(mine, idle=idle, env={"VCOL_CONFIG_DIR": conf, "VCOL_RUN_DIR": os.path.join(d, "run")})
    p = Far(s)
    with open(os.path.join(d, "server.pub")) as f:
        pub = f.read()
    p.at = p.server(ADD, name="Store", address="localhost:%d" % w.port, key="0:me.key", peer=pub)["no"]
    return t, w, s, p, fp, pub


def cut(f, *a, sure=True):               # it fails because of the connection. sure: it was certainly not done
    try:
        f(*a)
    except Fail as e:
        assert e.code == -5 or "connection" in str(e) or "anew" in str(e), e
        return str(e)
    raise AssertionError("it went through")


# ---- the tests
def servers(d):                          # the list, keys, and what is never told
    t, w, s, p, fp, pub = world(d)
    l, k = p.servers()
    assert l[0]["address"] == "localhost:%d" % w.port and not l[0]["hidden"] and l[0]["key_id"] == "0:me.key" and l[0]["fp"] == fp["server"] and l[0]["state"] == OFF, l
    assert [(x[1], x[2]) for x in k] == [(b"0:me.key", b"me")] and k[0][3].decode() == fp["me"], k
    assert p.server(TRY, p.at) == {"rights": "rwu", "files": 0}
    p.open("a.vcol", create=True)
    assert p.server(TRY, p.at)["files"] == 1 and p.state()["state"] == READY and p.state()["rights"] == "rwu" and p.state()["used"] > 1e12
    # another key than its own, one that is not in its list, no key at all, a private one
    at = dict(address="localhost:%d" % w.port, key="0:me.key")
    assert "ANOTHER" in fails(-4, lambda: p.server(TRY, peer=fp["other"], **at)).upper()
    new = p.server(KEYGEN, name="mine two", password="a password")
    assert re.fullmatch("[0-9a-f]{64}", new["fingerprint"]) and new["key"] == "own:mine two"
    assert "a password" not in json.dumps(new)
    fails(-3, lambda: p.server(KEYGEN, name="mine two"))
    for bad in ("../x", "a/b", "", ".", "x\ny"):
        fails(-1, lambda: p.server(KEYGEN, name=bad))
    at["key"] = new["key"]
    assert "password" in fails(-4, lambda: p.server(TRY, peer=pub, **at))
    assert "password" in fails(-4, lambda: p.server(TRY, peer=pub, password="wrong", **at))
    fails(-4, lambda: p.server(TRY, peer=pub, password="a password", **at))
    for peer in ("", "x", "0" * 63, open(os.path.join(d, "server.key")).read(), pub[:200]):
        fails(-1, lambda: p.server(TRY, peer=peer, **at))
    for key in ("0:../server.key", "0:nothing.key", "7:me.key", "own:../../mine/me", "/etc/passwd", os.path.join(d, "server.key")):
        e = refused(lambda: p.server(TRY, peer=pub, address=at["address"], key=key))
        assert d not in str(e), e
    # that key is allowed now: its password is asked for once
    t.allow("%s rwu\n%s r\n" % (fp["me"], new["fingerprint"]))
    q = Far(s, secret=p.secret)
    q.at = p.server(ADD, name="Two", peer=pub, password="a password", **at)["no"]
    assert q.list() == ["a.vcol"] and q.state()["rights"] == "r"
    s.end()
    s = Service(os.path.join(d, "mine"), env={"VCOL_CONFIG_DIR": os.path.join(d, "conf"), "VCOL_RUN_DIR": os.path.join(d, "run")})
    r = Far(s)
    r.at = q.at
    assert [x["name"] for x in r.servers()[0]] == ["Store", "Two"]
    fails(-4, r.list)
    assert r.state()["state"] == LOCKED
    fails(-4, lambda: r.server(CONNECT, r.at, password="wrong"))
    r.server(CONNECT, r.at, password="a password")
    assert r.list() == ["a.vcol"]
    # nothing about the password or a path anywhere in what is kept or said
    kept = open(os.path.join(d, "conf", "servers")).read()
    assert "a password" not in kept and (WIN or oct(os.stat(os.path.join(d, "conf", "servers")).st_mode & 0o777) == "0o600")
    assert d not in repr(r.ask(SERVERS)[0]) and b"a password" not in r.ask(SERVERS)[0]
    # changed, with names that are taken, and removed. An address that is a number is not shown, not in messages either
    fails(-3, lambda: r.server(ALTER, r.at, name="Store"))
    gone = free()
    r.server(ALTER, r.at, name="Three", address="127.0.0.1:%d" % gone)
    x = r.state()
    assert x["name"] == "Three" and x["address"] is None and x["hidden"] == 1, x
    r.server(LEAVE, r.at)
    e = str(refused(r.list))
    assert "127.0.0.1" not in e and "127.0.0.1" not in r.state()["text"] and b"127.0.0.1" not in b"".join(r.told), e
    r.server(REMOVE, r.at)
    assert [x["name"] for x in r.servers()[0]] == ["Store"]
    fails(-2, r.list)
    s.end()
    t.end()


def rights(d):                           # reading only, a folder of its own, what belongs to the other computer, and rights that change
    t, w, s, p, fp, pub = world(d)
    os.mkdir(os.path.join(t.root, "sales"))
    with open(os.path.join(t.root, "notes.txt"), "w") as f:
        f.write("x")
    p.open("sales/a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY); INSERT INTO t VALUES (1), (2)", CHANGE)
    assert p.list() == ["sales"] and p.list("sales") == ["sales/a.vcol"]
    for path in ("../conf/servers", "/etc/passwd", "sales/../../x.vcol", "notes.txt"):
        e = refused(p.open, path)
        assert d not in str(e), e
    # programs and their approval belong to the computer where the file is
    for what in list(range(30, 40)) + list(range(41, 60)):
        try:
            p.ask(DO, (1, p.file), (2, what), (3, "x"), (5, 1))
        except Fail as e:
            assert e.code < 0 and d not in str(e), e
    assert "p" not in p.state()["rights"]
    e = fails(-4, p.sql, "CREATE TRIGGER g AFTER INSERT ON t BEGIN UPDATE t SET id = id; END", CHANGE)
    t.allow("%s r sales\n" % fp["me"])
    until(lambda: refusing(lambda: p.sql("INSERT INTO t VALUES (77)", CHANGE)) or time.sleep(0.3))
    until(lambda: (time.sleep(0.1), refusing(p.list), p.state()["state"] == READY and p.state()["rights"] == "r")[2])
    assert p.list() == ["a.vcol"]
    p.open("a.vcol")
    n = p.sql("SELECT count(*) FROM t")[0][0]
    fails(-4, p.sql, "INSERT INTO t VALUES (9)", CHANGE)
    fails(-4, lambda: p.open("b.vcol", create=True))
    fails(-4, lambda: p.ask(DO, (1, p.file), (2, 16), (3, "x"), (5, 1)))
    p.open("a.vcol")
    assert p.sql("SELECT count(*) FROM t") == [(n,)] and not os.path.exists(os.path.join(t.root, "sales", "b.vcol"))
    v = Work(p)
    k = v.send("x.csv", b"id\n50\n")
    e = refused(lambda: v.go("import", k, database="main", table="t", columns=same("id")))
    assert e.code == -4, e
    assert v.go("export", path="t.csv", format="csv", database="main", table="t")["rows"] == n and os.path.exists(os.path.join(d, "mine", "t.csv"))
    # no longer in the list
    t.allow("# nobody\n")
    until(lambda: (time.sleep(0.2), refusing(p.list), p.state()["state"] == REFUSED)[2])
    refused(p.sql, "SELECT 1")
    s.end()
    t.end()


def refused(f, *a):
    try:
        f(*a)
    except Fail as e:
        return e
    raise AssertionError("it went through")


def refusing(f):
    try:
        f()
    except Fail as e:
        return e


def once(d):                             # a change is never made twice, whatever breaks
    t, w, s, p, fp, pub = world(d)
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (n INT)", CHANGE)
    done = []
    for k in range(12):                  # the answer is lost: it was done, and the page hears that late, but once
        w.hold = True
        no = p.send(QUERY, (1, p.file), (2, "INSERT INTO t VALUES (%d)" % k), CHANGE)
        time.sleep(0.05 if k % 3 else 0)
        w.cut(stay=True)
        w.open = False
        time.sleep(0.02)
        w.open = True
        try:
            p.wait(no)
            done.append(k)
        except Fail as e:
            assert "not done" in str(e) or "before this was done" in str(e) or "no connection" in str(e) or str(e).endswith("the connection to the server broke"), e      # the last one: it never left this computer; what is in the table proves it
        until(lambda: p.state()["state"] == READY)
        p.open("a.vcol")
        got = [x[0] for x in p.sql("SELECT n FROM t ORDER BY n")]
        assert got == done, (k, got, done)
    assert len(done) >= 8, done
    # in a transaction: it was given up with the connection
    p.ask(DO, (1, p.file), (2, 2), (5, 1))
    p.sql("INSERT INTO t VALUES (100)", CHANGE)
    w.hold = True
    no = p.send(QUERY, (1, p.file), (2, "INSERT INTO t VALUES (101)"), CHANGE)
    time.sleep(0.05)
    w.cut()
    assert "before this was done" in cut(p.wait, no)
    until(lambda: p.state()["state"] == READY)
    cut(p.sql, "SELECT 1")               # the file of the old connection
    p.open("a.vcol")
    assert p.sql("SELECT count(*) FROM t WHERE n > 99") == [(0,)]
    # a read fails at once, also while nobody is there, and other files go on
    w.hold = True
    no = p.send(QUERY, (1, p.file), (2, "SELECT * FROM t"))
    time.sleep(0.05)
    w.cut(stay=True)
    b = time.monotonic()
    cut(p.wait, no)
    cut(p.list)
    assert time.monotonic() - b < 1 and p.state()["state"] == LOST and p.state()["retry"] >= 0
    far_no, p.at = p.at, None
    p.open("here.vcol", create=True)
    assert p.sql("SELECT 1") == [(1,)]
    p.at = far_no
    w.open = True
    p.server(CONNECT, p.at)
    until(lambda: p.state()["state"] == READY, 5)
    # the server dies with a change on its way: its notes tell
    p.open("a.vcol")
    w.hold = True
    no = p.send(QUERY, (1, p.file), (2, "INSERT INTO t VALUES (200)"), CHANGE)
    time.sleep(0.5)
    t.end(KILL)
    t.start()
    w.hold = False
    p.wait(no)                           # it was done, and this is its answer
    until(lambda: p.state()["state"] == READY)
    p.open("a.vcol")
    assert p.sql("SELECT count(*) FROM t WHERE n = 200") == [(1,)]
    # told without being asked
    assert [far(one(one(m, 22), 1))["state"] for m in p.told if one(m, 22)].count(READY) > 5
    # ended by the person: nothing is tried
    p.server(LEAVE, p.at)
    time.sleep(0.5)
    assert p.state()["state"] == OFF
    assert p.list() == ["a.vcol"] and p.state()["state"] == READY      # asking for something connects it
    s.end()
    t.end()


def same(*names):
    return [{"from": n, "to": n} for n in names]


class Work:
    def __init__(self, p):
        self.p = p

    def send(self, name, data, cut=1 << 20):
        k = zag(one(one(self.p.ask(20, (1, self.p.file), (2, name), (3, len(data)))[-1], 10), 1))
        for z in range(0, len(data), cut):
            self.p.ask(21, (1, self.p.file), (2, k), (3, data[z:z + cut]))
        return k

    def begin(self, what, take=0, path=None, note=None, folder=0, **j):
        return self.p.send(22, (1, self.p.file), (2, what), (3, take), (4, json.dumps(j)), *([(5, folder), (6, path)] if path is not None else []), *([(7, json.dumps(note))] if note else []))

    def go(self, *a, **k):
        return json.loads(one(one(self.p.wait(self.begin(*a, **k))[-1], 10, b""), 2, b"null") or b"null")


def when(p, no, phase, part):            # waits until question no has come so far
    while True:
        for m in p.got[no]:
            x = one(m, 20)
            if x and (one(x, 1) in (b"look", b"read", b"add", b"write") if phase == "there" else one(x, 1) == phase.encode() and one(x, 2, 0) >= part * (one(x, 3, 0) or 1 << 62)):
                return
            assert one(m, 9) is None and not one(m, 2), (phase, p.got[no][-1])
        del p.got[no][:-1]
        m = p.hear()
        i = one(m[1], 1, 0)
        (p.got[i] if i else p.told).append(m[1])


def jobs(d):                             # files to and from a server, through breaks
    app.check_all = False
    t, w, s, p, fp, pub = world(d)
    p.open("a.vcol", create=True)
    v, mine = Work(p), os.path.join(d, "mine")
    n = 400000
    csv = ("id,v,name\n" + "".join("%d,%d,row %d of many\n" % (x, x % 977, x * 7919 % n) for x in range(n))).encode()
    rest = lambda: [x for x in os.listdir(mine) + os.listdir(t.root) if ".take-" in x or ".tmp" in x]
    k = v.send("big.csv", csv)
    v.go("look", k)
    w.rate = 20 << 20
    for part in (0.2, 0.7):              # cut while it is sent
        no = v.begin("import", k, database="main", table="t%d" % (part * 10), new=True, columns=same("id", "v", "name"))
        when(p, no, "send", part)
        w.cut()
        r = json.loads(one(one(p.wait(no)[-1], 10), 2))
        assert r["rows"] == n, r
        until(lambda: p.state()["state"] == READY)
        cut(v.send, "big.csv", b"x")     # the file of before
        p.open("a.vcol")
        k = v.send("big.csv", csv)
    no = v.begin("import", k, database="main", table="late", new=True, columns=same("id", "v", "name"))
    when(p, no, "there", 0)
    w.cut(stay=True)
    time.sleep(1.5)                      # it ends there while nobody is connected
    w.open = True
    assert json.loads(one(one(p.wait(no)[-1], 10), 2))["rows"] == n
    until(lambda: p.state()["state"] == READY)
    p.open("a.vcol")
    assert p.sql("SELECT (SELECT count(*) FROM t2), (SELECT count(*) FROM t7), (SELECT count(*) FROM late)") == [(n, n, n)]
    v = Work(p)
    no = v.begin("export", path="big.csv", format="csv", database="main", table="t2")
    when(p, no, "fetch", 0.2)
    w.cut()
    assert json.loads(one(one(p.wait(no)[-1], 10), 2))["rows"] == n
    assert open(os.path.join(mine, "big.csv"), "rb").read().replace(b"\r\n", b"\n") == csv
    until(lambda: p.state()["state"] == READY)
    p.open("a.vcol")
    refused(v.go, "backup", 0, "big.csv")
    v.go("backup", 0, "copy.vcol")
    r = subprocess.run([VCOL, "sql", os.path.join(mine, "copy.vcol"), "SELECT count(*) AS c FROM late"], capture_output=True, text=True)
    assert str(n) in r.stdout, r
    v.go("verify")
    # stopped, on the way and there
    w.rate = 20 << 20
    for part in (0.3, None):
        no = v.begin("import", v.send("big.csv", csv), database="main", table="stopped", new=True, columns=same("id", "v", "name"))
        when(p, no, "there" if part is None else "send", part)
        p.ask(CANCEL, (1, no))
        assert "stopped" in str(refused(p.wait, no))
        assert "stopped" not in json.dumps(p.sql("SELECT table_name FROM information_schema.tables"))
    w.rate = 0
    # work goes on without its page
    k = Work(p).send("big.csv", csv)
    Work(p).begin("import", k, database="main", table="alone", new=True, columns=same("id", "v", "name"), note={"id": "z", "name": "x"})
    time.sleep(0.05)
    p.close()
    q = Far(s, secret=p.secret)
    q.at = p.at
    until(lambda: q.servers() and re.search(rb'"id": "z"', q.ask(23)[-1]))
    until(lambda: all(one(x, 4) == 2 for f, x in read(one(q.ask(23)[-1], 21)) if f == 1))
    r = json.loads(one(one(q.ask(24, (1, next(one(x, 1) for f, x in read(one(q.ask(23)[-1], 21)) if f == 1)))[-1], 10), 2))
    assert r["rows"] == n, r
    q.open("a.vcol")
    assert q.sql("SELECT count(*) FROM alone") == [(n,)]
    q.ask(CLOSE, (1, q.file))
    until(lambda: not rest())
    s.end()
    t.end()


def said(p, no):                         # how a change ended for the page: True: done, False: not done, a number: so many of its commands; None: not known
    try:
        p.wait(no)
        return True
    except Fail as e:
        x = re.search(r"the first (\d+) (was|were) done", str(e))
        return int(x[1]) if x else None if "not known" in str(e) else True if "It was done" in str(e) else False


def anew_wal(d):                         # and with a log beside the file
    anew(d, True)


def anew(d, wal=False):                             # the server is killed in the middle of changes, again and again: what the page hears is what is in the file
    t, w, s, p, fp, pub = world(d)
    app.check_all = False
    seed = int(os.environ.get("SEED", time.time()))
    r = random.Random(seed)
    print("    seed", seed, flush=True)
    count = {}
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (n INT, x TEXT)", CHANGE)
    if wal:
        subprocess.run([VCOL, "db", os.path.join(t.root, "a.vcol"), "wal", "on"], check=True, capture_output=True)
    end = time.monotonic() + float(os.environ.get("LONG", 30))
    k = 0
    while time.monotonic() < end:
        k += 1
        kind = ("one", "big", "three", "database", "transaction")[k % 5] if "KIND" not in os.environ else os.environ["KIND"]
        w.hold = True
        if kind == "transaction":
            w.hold = False
            p.ask(DO, (1, p.file), (2, 2), (5, 1))
            p.sql("INSERT INTO t VALUES (%d, 'a'), (%d, 'b')" % (k, k), CHANGE)
            w.hold = True
            no = p.send(DO, (1, p.file), (2, 4), (5, 1))
        elif kind == "database":
            no = p.send(DO, (1, p.file), (2, 16), (3, "d%d" % k), (5, 1))
        else:
            sql = {"one": "INSERT INTO t VALUES (%d, 'x')" % k, "big": "INSERT INTO t SELECT %d, 'row ' || i FROM generate_series(1, 30000) AS g(i)" % k,
                   "three": "; ".join("INSERT INTO t VALUES (%d, '%d')" % (k, z) for z in range(3))}[kind]
            no = p.send(QUERY, (1, p.file), (2, sql), CHANGE)
        time.sleep(r.random() ** 2 * (0.12 if kind == "big" else 0.05))
        t.end(KILL)
        w.cut()
        t.start()
        got = said(p, no)
        until(lambda: p.state()["state"] == READY)
        p.open("a.vcol")
        n = p.sql("SELECT count(*) FROM t WHERE n = %d" % k)[0][0]
        if kind == "database":
            n = int('"d%d"' % k in json.dumps(json.loads(one(one(p.ask(DO, (1, p.file), (2, 14))[-1], 10), 2))))
        whole = {"one": 1, "big": 30000, "three": 3, "database": 1, "transaction": 2}[kind]
        name = "%s %s" % (kind, {True: "done", False: "not done", None: "not known"}.get(got, "part") if got is None or got is True or got is False else "part")
        count[name] = count.get(name, 0) + 1
        assert got is not None, (k, kind, "not known", n, seed)
        assert n == (whole if got is True else 0 if got is False else got), (k, kind, got, n, seed)
    print("   ", k, "times:", ", ".join("%s %d" % x for x in sorted(count.items())), flush=True)
    s.end()
    t.end()


def anew_work(d):                        # the same with long work: a table comes once or not at all
    app.check_all = False
    t, w, s, p, fp, pub = world(d)
    seed = int(os.environ.get("SEED", time.time()))
    r = random.Random(seed)
    p.open("a.vcol", create=True)
    n, v = 200000, Work(p)
    csv = ("id,name\n" + "".join("%d,row %d\n" % (x, x * 7919 % n) for x in range(n))).encode()
    p.sql("CREATE TABLE t (id INT, name TEXT, k INT DEFAULT 0)", CHANGE)
    all = 0
    for k in range(int(os.environ.get("TURNS", 8))):
        no = v.begin("import", v.send("x.csv", csv), database="main", table="t", columns=same("id", "name"))
        if k % 4:
            when(p, no, "there", 0)
        time.sleep(r.random() * 0.25)
        t.end(KILL)
        w.cut()
        t.start()
        all += n
        try:
            x = json.loads(one(one(p.wait(no)[-1], 10), 2))      # done before, or once more from the beginning: nobody has to do anything
            assert x["rows"] == n, (x, seed)
        except Fail as e:                    # it ended between the last byte in the file and the answer; the rows are counted below
            assert "The work was done" in str(e), (e, seed)
        until(lambda: p.state()["state"] == READY)
        p.open("a.vcol")
        assert p.sql("SELECT count(*) FROM t") == [(all,)], (k, all, seed)
    no = v.begin("export", folder=1000 + p.at, path="t.csv", format="csv", database="main", table="t")
    time.sleep(0.1)
    t.end(KILL)
    w.cut()
    t.start()
    assert json.loads(one(one(p.wait(no)[-1], 10), 2))["rows"] == all
    assert open(os.path.join(t.root, "t.csv"), "rb").read().count(b"\n") == all + 1
    s.end()
    t.end()


def on(d):                               # a file that is sent goes on where it was, whatever breaks
    app.check_all = False
    t, w, s, p, fp, pub = world(d)
    p.open("a.vcol", create=True)
    v, n = Work(p), 600000
    csv = ("id,name\n" + "".join("%d,row %d of many\n" % (x, x * 7919 % n) for x in range(n))).encode()
    k = v.send("x.csv", csv)
    w.rate, w.sent = 12 << 20, 0
    no = v.begin("import", k, database="main", table="t", new=True, columns=same("id", "name"))
    for z in range(1, 9):
        when(p, no, "send", z / 10)
        w.cut()
    assert json.loads(one(one(p.wait(no)[-1], 10), 2))["rows"] == n
    print("    %.1f MB went over the line for a file of %.1f MB, with 8 breaks" % (w.sent / 1e6, len(csv) / 1e6), flush=True)
    assert w.sent < len(csv) + 8 * (9 << 20) and w.sent < 3 * len(csv)
    until(lambda: p.state()["state"] == READY)
    p.open("a.vcol")
    assert p.sql("SELECT count(*), count(DISTINCT id), min(name), max(id) FROM t") == [(n, n, "row 0 of many", n - 1)]
    until(lambda: not [x for x in os.listdir(t.root) if ".take-" in x])
    # nobody comes back: what has come waits, and goes with the server
    k = v.send("x.csv", csv)
    no = v.begin("import", k, database="main", table="u", new=True, columns=same("id", "name"))
    when(p, no, "send", 0.3)
    p.ask(CANCEL, (1, no))
    assert "stopped" in str(refused(p.wait, no))
    until(lambda: not [x for x in os.listdir(t.root) if ".take-" in x])
    no = v.begin("import", v.send("x.csv", csv), database="main", table="u", new=True, columns=same("id", "name"))
    when(p, no, "send", 0.3)
    s.p.kill()
    s.p.communicate()
    time.sleep(1)
    assert [x for x in os.listdir(t.root) if ".take-" in x]
    t.end()
    assert not [x for x in os.listdir(t.root) if ".take-" in x], os.listdir(t.root)
    # and when it is killed, the next one clears away what it left
    t.start()
    s = Service(os.path.join(d, "mine"), env={"VCOL_CONFIG_DIR": os.path.join(d, "conf"), "VCOL_RUN_DIR": os.path.join(d, "run")})
    q = Far(s)
    q.at = p.at
    q.open("a.vcol")
    v = Work(q)
    no = v.begin("import", v.send("x.csv", csv), database="main", table="u", new=True, columns=same("id", "name"))
    when(q, no, "send", 0.3)
    t.end(KILL)
    assert [x for x in os.listdir(t.root) if ".take-" in x]
    w.cut(stay=True)
    t.start()
    assert not [x for x in os.listdir(t.root) if ".take-" in x], os.listdir(t.root)
    w.open = True
    assert json.loads(one(one(q.wait(no)[-1], 10), 2))["rows"] == n      # and the work is done nevertheless
    s.end()
    t.end()


def shake(d):                            # the connection breaks while both sides prove who they are: that is no wrong proof, and the server is not given up
    t, w, s, p, fp, pub = world(d)
    p.open("a.vcol", create=True)
    for n in [1, 7, 100, 1167, 1168, 1169, 1171, 1172, 1173, 2000, 4000, 6000] + [random.randrange(1, 7000) for k in range(12)]:
        w.most = n
        e = refused(lambda: p.server(TRY, p.at))
        assert e.code == -5, (n, e)
        w.cut(stay=True)
        w.open = True
        time.sleep(0.02)
        assert p.state()["state"] != REFUSED, n
    w.most = None
    p.server(CONNECT, p.at)
    until(lambda: p.state()["state"] == READY)
    s.end()
    t.end()


def programs(d):                         # with the letter p: made, changed, approved and run on the server, by the person's own doing. Without it: nothing of that
    t, w, s, p, fp, pub = world(d, rights="rwp")
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT); CREATE TABLE log (id INT)", CHANGE)
    assert p.state()["rights"] == "rwp"
    trig = "CREATE TRIGGER g AFTER INSERT ON t FOR EACH ROW BEGIN INSERT INTO log VALUES (NEW.id); END"
    p.sql(trig, CHANGE)
    p.sql("INSERT INTO t VALUES (1)", CHANGE)
    assert p.sql("SELECT * FROM log") == [(1,)]
    do = lambda what, *a: json.loads(one(one(p.ask(DO, (1, p.file), (2, what), *a, (5, 1))[-1], 10, b""), 2, b"null") or b"null")
    l = do(24, (3, "texts"))
    assert l["approved"] and [x["name"] for x in l["objects"]] == ["g"], l
    # programs that somebody else has put beside the file do not run before they are approved, not even for this key
    p.open("b.vcol", create=True)
    r = subprocess.run([VCOL, "sql", os.path.join(t.root, "b.vcol"), "CREATE TABLE t (id INT); CREATE TABLE log (id INT); INSERT INTO log VALUES (1); " + trig], capture_output=True, text=True, env={**os.environ, "VCOL_CONFIG_DIR": os.path.join(d, "else"), "VCOL_STATE_DIR": os.path.join(d, "else")})
    assert not r.returncode, r
    p.open("b.vcol")
    l = do(24, (3, "texts"))
    if not l["approved"]:
        refused(p.sql, "INSERT INTO t VALUES (2)", CHANGE)
        assert p.sql("SELECT count(*) FROM log") == [(1,)]
        do(25, (3, l["hash"]))
        p.sql("INSERT INTO t VALUES (2)", CHANGE)
        assert p.sql("SELECT count(*) FROM log") == [(2,)]
    else:
        raise AssertionError("approved without anybody")
    # no files of the server through a program or a command
    for sql in ("COPY t TO '%s'" % os.path.join(d, "out.csv"), "COPY t FROM '/etc/passwd'"):
        refused(p.sql, sql, CHANGE)
    assert not os.path.exists(os.path.join(d, "out.csv"))
    # the letter is taken away: at once, without anybody asking for something
    t.allow("%s rw\n" % fp["me"])
    b = time.monotonic()
    until(lambda: p.state()["rights"] == "rw", 5)
    print("    other rights after %.1f s" % (time.monotonic() - b), flush=True)
    assert time.monotonic() - b < 3
    until(lambda: p.state()["state"] == READY)
    p.open("a.vcol")
    for f in (lambda: p.sql("DROP TRIGGER g", CHANGE), lambda: do(26, (3, trig.replace("g ", "k ", 1))), lambda: do(27, (3, "trigger"), (4, "g")), lambda: do(25, (3, l["hash"]))):
        fails(-4, f)
    # p without w is nothing
    t.allow("%s rp\n" % fp["me"])
    until(lambda: p.state()["rights"] == "r", 5)
    until(lambda: p.state()["state"] == READY)
    p.open("a.vcol")
    fails(-4, lambda: do(25, (3, l["hash"])))
    t.allow("# nobody\n")
    b = time.monotonic()
    until(lambda: p.state()["state"] == REFUSED, 5)
    assert time.monotonic() - b < 4
    s.end()
    t.end()


def there(d):                            # exports and copies into the folder of the server
    app.check_all = False
    t, w, s, p, fp, pub = world(d)
    os.makedirs(os.path.join(t.root, "out"))
    os.makedirs(os.path.join(d, "mine", "away"))
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT, x TEXT); INSERT INTO t SELECT i, 'row ' || i FROM generate_series(1, 200000) AS g(i)", CHANGE)
    v, far_no = Work(p), 1000 + p.at
    csv = dict(format="csv", database="main", table="t")
    assert v.go("export", folder=far_no, path="out/t.csv", **csv)["rows"] == 200000
    assert open(os.path.join(t.root, "out", "t.csv"), "rb").read().count(b"\n") == 200001 and not os.listdir(os.path.join(d, "mine", "away"))
    assert refused(lambda: v.go("export", folder=far_no, path="out/t.csv", **csv)).code == -3
    assert v.go("export", folder=far_no, path="out/t.csv", replace=True, **csv)["rows"] == 200000
    v.go("backup", folder=far_no, path="out/copy.vcol")
    assert refused(lambda: v.go("backup", folder=far_no, path="out/copy.vcol")).code == -3
    assert "out/copy.vcol" in p.list("out") and "out/t.csv" not in p.list("out")
    more = [one(x, 1).decode() for f, x in read(one(p.ask(LIST, (1, far_no), (2, "out"), (3, 1))[0], 4)) if f == 1]
    assert "out/t.csv" in more, more
    for bad in ("../x.csv", "/etc/x.csv", "out/../../x.csv", ".x.csv", "none/x.csv", "", "out/x.exe"):
        e = refused(lambda: v.go("export", folder=far_no, path=bad, **csv))
        assert d not in str(e), e
    if not WIN:
        os.symlink(d, os.path.join(t.root, "link"))
        refused(lambda: v.go("export", folder=far_no, path="link/x.csv", **csv))
    assert not os.path.exists(os.path.join(d, "x.csv"))
    assert "not on another" in str(refused(lambda: v.go("export", folder=far_no + 7, path="x.csv", **csv)))
    # a break: it goes on there
    no = v.begin("export", folder=far_no, path="out/again.csv", **csv)
    time.sleep(0.05)
    w.cut()
    assert json.loads(one(one(p.wait(no)[-1], 10), 2))["rows"] == 200000
    # reading only
    t.allow("%s r\n" % fp["me"])
    until(lambda: p.state()["rights"] == "r" and p.state()["state"] == READY)
    p.open("a.vcol")
    fails(-4, lambda: v.go("export", folder=far_no, path="out/no.csv", **csv))
    assert v.go("export", path="here.csv", **csv)["rows"] == 200000
    assert sorted(os.listdir(os.path.join(t.root, "out"))) == ["again.csv", "copy.vcol", "t.csv"], os.listdir(os.path.join(t.root, "out"))
    assert not [one(x, 1) for f, x in read(one(p.ask(LIST, (1, far_no), (2, "out"), (3, 1))[0], 4)) if f == 1 and one(x, 1).endswith(b".csv")]
    s.end()
    t.end()


def key(d):                              # a key that lies anywhere, by its path
    t, w, s, p, fp, pub = world(d)
    away = os.path.join(d, "away")
    os.makedirs(away)
    fp.update(keygen(away, "far away"))
    t.allow("%s rw\n" % fp["far away"])
    at = dict(address="localhost:%d" % w.port, peer=pub)
    path = os.path.join(away, "far away.key")
    assert p.server(TRY, key="path:" + path, **at)["rights"] == "rw"
    q = Far(s, secret=p.secret)
    q.at = p.server(ADD, name="Away", key="path:" + path, **at)["no"]
    assert q.list() == [] and q.state()["rights"] == "rw"
    x = b"".join(q.ask(SERVERS)) + b"".join(q.told)
    assert away.encode() not in x and b"far away" in x                # its name is shown, the path is not
    same_words = set()
    with open(os.path.join(away, "no.key"), "w") as f:
        f.write("something else that is secret")
    for bad in (os.path.join(away, "nothing.key"), os.path.join(away, "no.key"), away + "/x/y.key"):
        e = str(refused(lambda: p.server(TRY, key="path:" + bad, **at)))
        assert d not in e and "secret" not in e
        same_words.add(e)
    assert len(same_words) == 1, same_words
    for bad in ("", "/etc/passwd", "far away.key", "~", "/etc/shadow", path + "\n", "../x.key"):
        assert "whole path" in str(refused(lambda: p.server(TRY, key="path:" + bad, **at))), bad
    s.end()
    t.end()


def past(d):                             # the history of a file on a server: seen from here, switched only there
    t, w, s, p, fp, pub = world(d)
    p.open("h.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, a TEXT)", CHANGE)
    assert story(p, 1) == {"on": False, "exists": False}
    for do in (2, 3):
        fails(-4, story, p, do)
    fails(-4, lambda: p.ask(32, (1, p.file)))
    assert not os.path.exists(os.path.join(t.root, "h.vcol.hist"))
    r = subprocess.run([VCOL, "history", os.path.join(t.root, "h.vcol"), "on"], capture_output=True, text=True)
    assert not r.returncode, r.stderr
    p.sql("INSERT INTO t VALUES (1, 'x'), (2, 'y')", CHANGE)
    p.sql("UPDATE t SET a = 'z' WHERE id = 2 KEEP VERSION", CHANGE)
    p.ask(DO, (1, p.file), (2, 19), (3, "t"), (4, "u"), (5, 1))
    v = Work(p)
    v.go("import", v.send("x.csv", b"id\n50\n"), database="main", table="u", columns=same("id"))
    e = story(p, without_cleanup=True)["entries"]
    assert [x["how"] for x in e] == ["import", "app", "SQL UPDATE", "SQL INSERT", "switched on"], e
    assert all(x["who"] == "key:" + fp["me"] and x["host"] == "network" for x in e[:4]), e
    assert "path" not in story(p, 1) and t.root not in json.dumps(story(p, 1))
    assert "rename" in e[1]["ops"] and story(p, 1)["on"] and not any(x in json.dumps(e) for x in (d, "127.0.0.1"))
    w.cut()
    assert until(lambda: p.state()["state"] == READY and not refusing(p.list))      # a list as well: right after the cut the state can still be that of the old connection
    p.open("h.vcol")
    assert len(story(p, without_cleanup=True)["entries"]) == 5
    # only reading: the history too, but nothing else
    t.allow("%s r\n" % fp["me"])
    until(lambda: (time.sleep(0.1), refusing(p.list), p.state()["state"] == READY and p.state()["rights"] == "r")[2])
    p.open("h.vcol")
    assert story(p)["entries"]
    fails(-4, p.sql, "RESTORE TABLE u TO VERSION 1", CHANGE)
    s.end()
    t.end()


def first(d):                            # a server that speaks version 1 only
    global VCOL
    now, VCOL = VCOL, os.environ["OLD1"]
    t, w, s, p, fp, pub = world(d)
    s.end()
    VCOL = now
    app.VCOL = now
    s = Service(os.path.join(d, "mine"), env={"VCOL_CONFIG_DIR": os.path.join(d, "conf"), "VCOL_RUN_DIR": os.path.join(d, "run")})
    at = p.at
    p = Far(s)
    p.at = at
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT); INSERT INTO t VALUES (1)", CHANGE)
    v = Work(p)
    assert v.go("import", v.send("x.csv", b"id\n2\n"), database="main", table="t", columns=same("id"))["rows"] == 1
    assert p.sql("SELECT count(*) FROM t") == [(2,)]
    assert "older" in str(refused(lambda: v.go("export", folder=1000 + p.at, path="x.csv", format="csv", database="main", table="t")))
    w.hold = True
    no = p.send(QUERY, (1, p.file), (2, "INSERT INTO t VALUES (3)"), CHANGE)
    time.sleep(0.05)
    w.cut()
    p.wait(no)
    s.end()
    t.end()


def through(name):                       # a test of app.py once more, with its files on a server that has the same folder
    def run(d):
        base = d
        d = os.path.join(base, "files")
        os.mkdir(d)
        fp = keygen(base, "server", "me")
        t = Store(base, "%s rwu\n" % fp["me"], "files")
        conf = os.path.join(base, "conf")
        os.makedirs(os.path.join(conf, "keys"))
        os.replace(os.path.join(base, "me.key"), os.path.join(conf, "keys", "me.key"))

        there = []

        class There(Far):
            def __init__(self, *a, **k):
                super().__init__(*a, **k)
                if " 101 " in self.answer and hasattr(self, "secret"):
                    there.append(there[0] if there else self.server(ADD, name="S", address="localhost:%d" % t.port, key="own:me", peer=fp["server"])["no"])
                    self.at = there[0]
        was, app.Page = app.Page, There
        os.environ["VCOL_CONFIG_DIR"] = conf
        try:
            TESTS[name](d)
        finally:
            app.Page = was
            t.end()
    return run


def old(d):                              # a server that does not know the app
    fp = keygen(d, "server")
    os.makedirs(os.path.join(d, "mine"))
    fp.update(keygen(os.path.join(d, "mine"), "me"))
    global VCOL
    now, VCOL = VCOL, os.environ["OLD"]
    t = Store(d, "%s rwu\n" % fp["me"])
    VCOL = now
    s = Service(os.path.join(d, "mine"), env={"VCOL_CONFIG_DIR": os.path.join(d, "conf")})
    p = Far(s)
    assert "before this app" in str(refused(lambda: p.server(TRY, address="localhost:%d" % t.port, key="0:me.key", peer=fp["server"])))
    s.end()
    t.end()


def speed(d):                            # not a test: one way there and back
    t, w, s, p, fp, pub = world(d)
    app.check_all = False
    p.server(ALTER, p.at, address="localhost:%d" % t.port)
    for where, no in (("here", None), ("server", p.at)):
        p.at = no
        p.open("s.vcol", create=True)
        p.sql("CREATE TABLE t (id INT, x TEXT); INSERT INTO t SELECT i, 'row ' || i FROM generate_series(1, 200000) AS g(i)", CHANGE)
        for q in ("SELECT 1", "SELECT * FROM t LIMIT 1000", "SELECT * FROM t LIMIT 100000"):
            m = []
            for _ in range(20):
                b = time.perf_counter()
                p.sql(q)
                m.append(time.perf_counter() - b)
            print("    %-7s %-32s %8.2f ms" % (where, q, sorted(m)[10] * 1000))
    s.end()
    t.end()


NET = {f.__name__: f for f in (servers, rights, once, jobs, anew, anew_wal, anew_work, on, shake, programs, there, key, past)}
NET.update({"far_" + x: through(x) for x in ("values", "pages", "together", "ends", "works", "types")})


def main(tests, more={}):
    bad = 0
    for name in sys.argv[2:] or tests:
        with tempfile.TemporaryDirectory(prefix="vcol_net_", ignore_cleanup_errors=WIN) as d:
            t = time.monotonic()
            d = os.path.realpath(d)
            try:
                {**tests, **more}[name](d)
                print("  PASS  %s (%.1f s)" % (name, time.monotonic() - t), flush=True)
            except Exception:
                import traceback
                traceback.print_exc()
                print("  FAIL  %s" % name, flush=True)
                bad += 1
                for p in begun:
                    if p.poll() is None:
                        stop(p, KILL)
    return bad


if __name__ == "__main__":
    first_ones = {"old": old, "first": first, "speed": speed}
    bad = main({**NET, **{x: first_ones[x] for x, e in (("old", "OLD"), ("first", "OLD1")) if e in os.environ}}, first_ones)
    if not sys.argv[2:]:                 # a file as a whole: a file of its own
        bad += subprocess.run([sys.executable, os.path.join(HERE, "app_file.py"), VCOL]).returncode
    sys.exit(bad != 0)
