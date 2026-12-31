"""The service of the database app: app.py PROGRAM [NAME ...]. A page that is written here in Python asks it, also as nobody should. With protoc at hand every answer is also read by it."""
import atexit, base64, gzip, hashlib, json, os, random, re, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time

VCOL = os.path.abspath(sys.argv[1])
HERE = os.path.dirname(os.path.abspath(__file__))
PROTO = os.path.join(HERE, "..", "backend", "utils")
PROTOC = shutil.which("protoc")
HELLO, LIST, OPEN, CLOSE, QUERY, PAGE, DROP, CANCEL, DO, LOOK = range(2, 12)


def num(v):
    o = bytearray()
    while v > 127:
        o.append(v & 127 | 128)
        v >>= 7
    o.append(v)
    return bytes(o)


def msg(*fields):
    o = b""
    for f, v in fields:
        if isinstance(v, str):
            v = v.encode()
        o += num(f << 3 | 2) + num(len(v)) + v if isinstance(v, (bytes, bytearray)) else num(f << 3) + num(int(v))
    return o


def read(b):
    p = 0

    def n():
        nonlocal p
        v = s = 0
        while True:
            x = b[p]
            p += 1
            v |= (x & 127) << s
            s += 7
            if x < 128:
                return v
    while p < len(b):
        t = n()
        if t & 7 == 0:
            yield t >> 3, n()
        elif t & 7 == 1:
            yield t >> 3, struct.unpack("<d", b[p:p + 8])[0]
            p += 8
        else:
            k = n()
            yield t >> 3, b[p:p + k]
            p += k


def zag(v):
    return v >> 1 ^ -(v & 1)


def one(b, f, no=None):
    for k, v in read(b):
        if k == f:
            return v
    return no


def value(b):
    for f, v in read(b):
        return bool(v) if f == 1 else zag(v) if f == 2 else v if f in (3, 7) else v.decode()


def column(b, n):
    out, nulls = [], None
    for f, v in read(b):
        if f == 2:
            nulls = v
        if f < 3:
            continue
        for _, x in read(v):
            if f in (3, 4):
                p = 0
                while p < len(x):
                    e = p
                    while x[e] & 128:
                        e += 1
                    k = one(b"\x08" + x[p:e + 1], 1)
                    out.append(bool(k) if f == 3 else zag(k))
                    p = e + 1
            elif f == 5:
                out += struct.unpack("<%dd" % (len(x) // 8), x)
            else:
                out.append(x.decode() if f == 6 else x if f == 7 else value(x))
    out = out or [None] * n
    assert len(out) == n, (len(out), n)
    return [None if nulls and nulls[k >> 3] >> (k & 7) & 1 else v for k, v in enumerate(out)]


WIN = os.name == "nt"
KILL = 9
GROUP = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if WIN else {}      # Windows tells Ctrl-Break only to a group
begun = []                               # what was started and may have to be ended when a test fails


def stop(p, how=signal.SIGINT):
    if how == KILL:
        p.kill()
    else:
        p.send_signal(signal.CTRL_BREAK_EVENT if WIN else how)


NOBODY = tempfile.mkdtemp(prefix="vcol_app_none_")
atexit.register(shutil.rmtree, NOBODY, True)


class Fail(Exception):
    def __init__(self, code, text, rows=None):
        super().__init__("%d %s" % (code, text))
        self.code = code
        self.rows = json.loads(rows) if rows else None


class SignedOut(Exception):
    pass


class Service:
    def __init__(self, *folders, idle=30, more=(), data=None, env=None):      # data: where the file of users and the settings are; never the users of whoever runs the tests
        own = {"VCOL_DATA_DIR": data, "VCOL_CONFIG_DIR": data} if data else {"VCOL_DATA_DIR": NOBODY}
        self.p = subprocess.Popen([VCOL, "app", *folders, "--idle", str(idle), *more], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env={**os.environ, **own, **(env or {})}, **GROUP)
        begun.append(self.p)
        a = self.p.stdout.readline().strip()
        assert re.fullmatch(r"http://127\.0\.0\.1:\d+/#[0-9a-f]{32}", a), a + self.p.stderr.read()
        self.code = a.split("#")[1]
        self.port = int(a.split(":")[2].split("/")[0])
        self.host = "127.0.0.1:%d" % self.port

    def raw(self, b, more=0.0):
        s = socket.create_connection(("127.0.0.1", self.port), 15)
        s.sendall(b)
        o = b""
        try:
            while True:
                k = s.recv(65536)
                if not k:
                    break
                o += k
        except ConnectionError:
            pass
        s.close()
        return o

    def get(self, path, host=None, extra=""):
        return self.raw(("GET %s HTTP/1.1\r\nHost: %s\r\n%s\r\n" % (path, host or self.host, extra)).encode())

    def end(self):
        stop(self.p)
        said = self.p.communicate(timeout=60)[1]
        assert self.p.returncode in (0, 9, 130) and "Sanitizer" not in said, "%d %s" % (self.p.returncode, said[:4000])


class Page:
    def __init__(self, s, code=None, secret=None, hello=True, **head):
        h = {"Host": s.host, "Upgrade": "websocket", "Connection": "keep-alive, Upgrade", "Sec-WebSocket-Version": "13", "Sec-WebSocket-Protocol": "vcol-app-1", "Origin": "http://" + s.host}
        key = base64.b64encode(os.urandom(16)).decode()
        h.update({"Sec-WebSocket-Key": key}, **{k.replace("_", "-"): v for k, v in head.items()})
        self.s = socket.create_connection(("127.0.0.1", s.port), 30)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.s.sendall(("GET /ws HTTP/1.1\r\n" + "".join("%s: %s\r\n" % x for x in h.items() if x[1] is not None) + "\r\n").encode())
        self.b, self.no, self.got, self.told, self.file = b"", 0, {}, [], None
        while b"\r\n\r\n" not in self.b:
            k = self.s.recv(65536)
            if not k:
                break
            self.b += k
        top, _, rest = self.b.partition(b"\r\n\r\n")
        self.answer = top.decode()
        if " 101 " not in self.answer:
            return
        self.b = rest
        want = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        assert "Sec-WebSocket-Accept: " + want in self.answer, self.answer
        if hello:
            w = one(self.ask(HELLO, *([(1, code or s.code)] if not secret else [(2, secret)]))[0], 3)
            self.secret, self.folders = one(w, 1).decode(), [v.decode() for f, v in read(w) if f == 3]

    def frame(self, op, b, fin=1, mask=True, bits=0):
        n, m = len(b), os.urandom(4)
        h = bytes([fin << 7 | bits | op, (128 if mask else 0) | (n if n < 126 else 126 if n < 65536 else 127)]) + (b"" if n < 126 else struct.pack(">H", n) if n < 65536 else struct.pack(">Q", n))
        if not mask:
            return h + b
        k = (m * (n // 4 + 1))[:n]
        return h + m + (int.from_bytes(b, "little") ^ int.from_bytes(k, "little")).to_bytes(n, "little")

    def hear(self):                      # one frame: its kind and its bytes; None: the other side has gone
        def need(n):
            while len(self.b) < n:
                k = self.s.recv(1 << 20)
                if not k:
                    raise EOFError
                self.b += k
        try:
            need(2)
            assert self.b[0] & 0x70 == 0 and self.b[0] & 128 and not self.b[1] & 128
            n, h = self.b[1] & 127, 2
            if n > 125:
                h = 4 if n == 126 else 10
                need(h)
                n = int.from_bytes(self.b[2:h], "big")
            need(h + n)
        except (EOFError, ConnectionError):
            return None
        op, x, self.b = self.b[0] & 15, self.b[h:h + n], self.b[h + n:]
        return op, x

    def send(self, kind, *fields):
        self.no += 1
        self.got[self.no] = []
        self.s.sendall(self.frame(2, msg((1, self.no), (kind, msg(*fields)))))
        return self.no

    def wait(self, no):
        while True:
            for m in self.got[no]:
                f = one(m, 9)
                if f is not None:
                    del self.got[no]
                    raise Fail(zag(one(f, 1)), one(f, 2, b"").decode(), one(f, 3))
            if self.got[no] and one(self.got[no][-1], 2):
                return self.got.pop(no)
            m = self.hear()
            if m is None:
                raise EOFError
            if m[0] != 2:
                continue
            if PROTOC and len(m[1]) < 100000 and check_all:
                r = subprocess.run([PROTOC, "-I", PROTO + "/app", "-I", PROTO + "/socks", "--decode=vcol.app.v1.Say", "app.proto"], input=m[1], capture_output=True)
                assert not r.returncode and not re.search(rb"^\s*\d+[ :{]", r.stdout, re.M), r.stderr + r.stdout[:500]
            i = one(m[1], 1, 0)
            if i:
                self.got[i].append(m[1])
            else:
                self.told.append(m[1])
                if one(m[1], 13) is not None:
                    raise SignedOut

    def ask(self, kind, *fields):
        return self.wait(self.send(kind, *fields))

    def open(self, path, **kw):
        self.file = one(one(self.ask(OPEN, (2, path), *([(3, 1)] if kw.get("create") else []))[0], 5), 1)
        return self.file

    def sql(self, text, *more):
        return rows(self.ask(QUERY, (1, self.file), (2, text), *more))

    def close(self):
        self.s.close()


class Rows(list):
    names, total, changed = (), None, 0


def result(answer):
    """the message with the result: the last word of an answer may be one of its own that has none"""
    return [one(m, 10) for m in answer if one(m, 10) is not None][-1]


def rows(answer):
    o = Rows()
    for m in answer:
        for f, v in read(m):
            if f == 6:
                o.names, o.total = [x.decode() for k, x in read(v) if k == 1], one(v, 2)
            elif f == 7:
                n = one(v, 1, 0)
                o += zip(*[column(x, n) for k, x in read(v) if k == 2])
            elif f == 8:
                o.changed += one(v, 1, 0)
    return o


def fails(code, f, *a):
    try:
        f(*a)
    except Fail as e:
        assert e.code == code, e
        return str(e)
    raise AssertionError("it went through")


check_all = True
CHANGE = (4, 1)


def frozen(d):
    """commands.json holds what a page asks too: frozen commands of SQL and of documents"""
    data = os.path.join(d, "own")
    os.mkdir(data, 0o700)
    env = {**os.environ, "VCOL_DATA_DIR": data, "VCOL_CONFIG_DIR": data}
    for name in "delete", "drop table":
        subprocess.run([VCOL, "commands", "freeze", "--use", "sql", name], env=env, check=True, capture_output=True)
    s = Service(d, data=data)
    p = Page(s)
    p.open("f.vcol", create=True)
    p.sql("CREATE TABLE t (a int); INSERT INTO t VALUES (1)", CHANGE)
    for text in "DELETE FROM t", "SELECT 1; DELETE FROM t", "WITH x AS (SELECT 1) DELETE FROM t", "DROP TABLE t":
        try:
            p.sql(text, CHANGE)
            raise AssertionError("it went through: " + text)
        except Fail as e:
            assert "frozen" in str(e), e
    assert p.sql("SELECT count(*) FROM t")[0][0] == 1
    p.close()
    s.end()


def values(d):
    s = Service(d)
    p = Page(s)
    assert p.folders == [os.path.basename(d)]
    p.open("v.vcol", create=True)
    p.sql("CREATE TABLE t (i BIGINT, f DOUBLE PRECISION, b BOOLEAN, d DECIMAL(20,3), t TEXT, y DATE, j JSONB, x BYTEA)", CHANGE)
    r = p.sql("INSERT INTO t VALUES (9223372036854775807, 0.1, true, 12345678901234567.125, 'Grüße 😀', '2026-12-28', '{\"a\":1}', X'00ff'), (-9223372036854775808, -1e300, false, -0.5, '', '1999-01-01', '[]', ''), (NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL), (0, 0, NULL, 1, 'x', NULL, 'null', NULL)", CHANGE)
    assert r.changed == 4
    r = p.sql("SELECT * FROM t")
    assert r.names == ["i", "f", "b", "d", "t", "y", "j", "x"] and r.total == 4, r.names
    assert r[0][:3] == (2**63 - 1, 0.1, True) and r[0][3] == "12345678901234567.125" and r[0][4] == "Grüße 😀" and r[0][5] == "2026-12-28" and json.loads(r[0][6]) == {"a": 1} and r[0][7] == b"\x00\xff", r[0]
    assert r[1][:3] == (-2**63, -1e300, False) and r[1][4] == "" and r[1][7] == b"" and r[2] == (None,) * 8 and r[3][2] is None, r[1:]
    p.sql("CREATE TABLE n (id INT PRIMARY KEY, v INT CHECK (v > 0))", CHANGE)
    try:
        p.sql("INSERT INTO n VALUES (1, 1), (2, -5), (3, 0)", CHANGE)
        raise AssertionError("it went through")
    except Fail as e:
        assert "row 1" in str(e) and e.rows["total"] == 2 and [x["given"] for x in e.rows["faults"]] == [1, 2], (e, e.rows)
        assert e.rows["faults"][0]["values"] == {"v": "-5", "id": "2"} and e.rows["faults"][0]["test"], e.rows
    try:
        p.sql("SELECT nothing")
        raise AssertionError("it went through")
    except Fail as e:
        assert e.rows is None, e.rows
    r = p.sql("SELECT 1 AS a UNION ALL SELECT 'x' UNION ALL SELECT NULL")
    assert sorted(map(str, (x[0] for x in r))) == ["1", "None", "x"], r
    cell = [msg((2, 14)), struct.pack("<Bd", 3 << 3 | 1, 2.5), msg((6, "it's")), msg((7, b"\0\1")), b""]
    r = p.sql("SELECT $1 + 1, $2, $3, $4, $5", *[(3, c) for c in cell])
    assert r[0] == (8, 2.5, "it's", b"\0\1", None), r
    r = p.sql("SELECT i FROM t WHERE i > 0; SELECT count(*) FROM t")
    assert len(r) == 2 and r[1] == (4,), r
    assert "nothing" in fails(-2, p.sql, "SELECT * FROM nothing")
    j = json.loads(one(one(p.ask(DO, (1, p.file), (2, 15))[0], 10), 2))
    assert "t" in json.dumps(j), j
    e = [(one(x, 1).decode(), one(x, 3)) for f, x in read(one(p.ask(LIST)[0], 4)) if f == 1]
    assert [x[0] for x in e] == ["v.vcol"] and e[0][1] == os.path.getsize(os.path.join(d, "v.vcol")), e
    s.end()


def pages(d):
    global check_all
    s = Service(d)
    p = Page(s)
    p.open("p.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, name TEXT); INSERT INTO t SELECT x, 'name ' || x FROM generate_series(1, 30000) AS g(x)", CHANGE)
    check_all = False
    no = p.send(QUERY, (1, p.file), (2, "SELECT * FROM t ORDER BY id"), (5, 10), (6, 1))
    r = rows(p.wait(no))
    assert len(r) == 10 and r.total == 30000
    r = rows(p.ask(PAGE, (1, p.file), (2, no), (3, 29990), (4, 50)))
    assert [x[0] for x in r] == list(range(29991, 30001)), r
    r = rows(p.ask(PAGE, (1, p.file), (2, no), (3, 0), (4, 30000)))
    assert [x[0] for x in r] == list(range(1, 30001)) and r[-1][1] == "name 30000"
    assert rows(p.ask(PAGE, (1, p.file), (2, no), (3, 90000), (4, 5))) == []
    p.sql("DELETE FROM t WHERE id > 5", CHANGE)
    assert rows(p.ask(PAGE, (1, p.file), (2, no), (3, 20000), (4, 1)))[0][0] == 20001      # what is kept stays as it was
    p.ask(DROP, (1, p.file), (2, no))
    fails(-2, p.ask, PAGE, (1, p.file), (2, no), (4, 5))
    p.sql("INSERT INTO t VALUES (100, '" + "x" * 3000000 + "')", CHANGE)
    r = p.sql("SELECT * FROM t WHERE id = 100")
    assert len(r) == 1 and len(r[0][1]) == 3000000
    check_all = True
    s.end()


def rights(d):
    s = Service(d)
    head, _, page = s.get("/").partition(b"\r\n\r\n")
    page = (head + b"\r\n\r\n" + (gzip.decompress(page) if b"Content-Encoding: gzip" in head else page)).decode()
    assert " 200 OK" in page and "Content-Security-Policy: default-src 'none'" in page and " 404 " in s.get("/../x").decode()
    own = re.findall(r'(?:src|href)="?/?([^" >]+\.(?:js|css|svg))', page)      # a bare page, or the real ones when they were built
    assert len(own) >= 2 and all(b" 200 OK" in s.get("/" + x) for x in own), own
    for bad in ("localhost:%d" % s.port, "127.0.0.1", "evil.example", "127.0.0.1:%d." % s.port):
        assert b" 403 " in s.get("/", host=bad), bad
        assert " 403 " in Page(s, hello=False, Host=bad).answer
    for bad in ("http://evil.example", "https://" + s.host, "http://localhost:%d" % s.port, "null", None):
        assert " 403 " in Page(s, hello=False, Origin=bad).answer, bad
    for head in ({"Upgrade": None}, {"Sec_WebSocket_Version": "12"}, {"Sec_WebSocket_Protocol": "other"}, {"Sec_WebSocket_Key": "short"}):
        assert " 400 " in Page(s, hello=False, **head).answer, head
    for bad in (b"POST / HTTP/1.1\r\nHost: %s\r\n\r\n", b"GET / HTTP/1.0\r\nHost: %s\r\n\r\n", b"GET / HTTP/1.1\r\nHost: %s\r\nHost: %s\r\n\r\n", b"GET / HTTP/1.1\r\nHost : %s\r\n\r\n", b"GET / HTTP/1.1\r\nHost: %s\r\nContent-Length: 5\r\n\r\nabcde",
                b"GET / HTTP/1.1\r\nHost: %s\r\n X: 1\r\n\r\n", b"GET / HTTP/1.1\r\nHost: %s\r\nA: \x00\r\n\r\n", b"GET / HTTP/1.1\nHost: %s\n\n\r\n\r\n", b"GET / HTTP/1.1\r\nHost: %s\r\nA: " + b"a" * 9000 + b"\r\n\r\n"):
        a = s.raw(bad.replace(b"%s", s.host.encode()))
        assert not a or b" 400 " in a, (bad[:80], a[:80])
    fails(-4, Page, s, "0" * 32)
    fails(-4, Page, s, "0" * 32)
    p = Page(s)
    fails(-4, Page, s)                                                # the code counts once
    q = Page(s, secret=p.secret)
    fails(-4, lambda: Page(s, secret=p.secret[:-1] + ("0" if p.secret[-1] != "0" else "1")))
    p.open("r.vcol", create=True)
    p.sql("CREATE TABLE t (a INT)", CHANGE)
    for name in ("../r.vcol", "/etc/passwd", ".hidden.vcol", "a/../r.vcol", "r.txt", "", "r.vcol\0", "x/./r.vcol", "a\\..\\r.vcol"):
        try:
            p.open(name)
        except Fail:
            continue
        raise AssertionError(name)
    if not WIN:
        os.symlink("/etc", os.path.join(d, "link"))
        fails(-4, p.open, "link/x.vcol")
    q.open("r.vcol")
    assert d not in fails(-2, q.open, "none.vcol")
    fails(-4, q.sql, "INSERT INTO t VALUES (1)")                       # a question that is not said to be a change changes nothing
    assert q.sql("SELECT count(*) FROM t")[0][0] == 0
    for text in ("COPY t TO '%s/out.csv'" % d, "COPY t FROM '/etc/passwd'"):
        for more in ((), (CHANGE,)):
            try:
                q.sql(text, *more)
            except Fail:
                continue
            raise AssertionError(text)
    fails(-4, q.ask, DO, (1, q.file), (2, 11), (3, os.path.join(d, "v2.vcol")), (5, 1))
    fails(-4, q.ask, DO, (1, q.file), (2, 23), (3, "t"), (4, "x.vcol"), (5, 1))
    assert sorted(os.listdir(d)) == sorted(x for x in os.listdir(d) if x.startswith(("r.vcol", "link", "r.qvcol"))), os.listdir(d)
    s.end()


def broken(d):
    """bytes that no page sends: the connection ends, the service goes on"""
    import random
    r = random.Random(5)
    s = Service(d)
    keep = Page(s)
    keep.open("b.vcol", create=True)

    def gone(p, b):
        p.s.sendall(b)
        while True:
            m = p.hear()
            if m is None:
                return
            if m[0] == 8:
                return struct.unpack(">H", m[1])[0]
    new = lambda: Page(s, secret=keep.secret)
    p = new()
    assert gone(p, p.frame(2, b"x", mask=False)) == 1002
    for op, kw, why in ((1, {}, 1003), (3, {}, 1002), (2, {"bits": 64}, 1002), (0, {}, 1002), (9, {"fin": 0}, 1002)):
        p = new()
        assert gone(p, p.frame(op, b"x", **kw)) == why, op
    p = new()
    assert gone(p, bytes([130, 254, 0, 5]) + b"mask" + b"12345") == 1002       # a length in more bytes than it needs
    p = new()
    assert gone(p, bytes([130, 255]) + struct.pack(">Q", 1 << 63) + b"mask") == 1002
    p = new()
    assert gone(p, p.frame(2, b"")) == 1008
    p = Page(s, hello=False)
    assert gone(p, p.frame(2, msg((1, 1), (LIST, b"")))) == 1008               # before the hello
    p = Page(s, hello=False)
    assert gone(p, p.frame(2, b"x" * 5000)) == 1009
    p = new()
    p.no += 1
    p.got[p.no] = []
    m = msg((1, p.no), (LIST, b""))
    p.s.sendall(p.frame(2, m[:1], fin=0) + p.frame(9, b"are you there") + b"".join(p.frame(0, m[k:k + 1], fin=k == len(m) - 1) for k in range(1, len(m))))
    assert p.hear() == (10, b"are you there") and one(p.wait(p.no)[0], 4) is not None
    p = new()                            # what breaks a rule of app.proto gets its answer, the connection stays, and nothing that stood there is said again
    for why, kind, body in (("Query.sql: it is there twice", QUERY, msg((2, "SELECT 1"), (2, "SELECT 2"))), ("Query: a field that it does not have", QUERY, msg((2, "SELECT 1"), (77, 1))), ("Login.password: no UTF-8", 12, msg((1, "ann"), (2, b"hush\xff"))),
                            ("Query.change: neither yes nor no", QUERY, msg((4, 2))), ("List.folder: a number that is too high", LIST, msg((1, 1 << 32))), ("Open.as: only another computer says that", OPEN, msg((2, "x.vcol"), (4, 1))),
                            ("Ask.ended: only another computer", 28, b""), ("Ask.hello: it was said already", HELLO, msg((1, "x")))):
        p.no += 1
        p.got[p.no] = []
        p.s.sendall(p.frame(2, msg((1, p.no), (kind, body))))
        said = fails(-1, p.wait, p.no)
        assert why in said and "hush" not in said, said
    fails(-14, p.ask, 4000)              # a question that nobody knows
    assert p.ask(LIST)
    p.no += 1
    assert gone(p, p.frame(2, msg((1, p.no), (LIST, b""), (CLOSE, b"")))) == 1008      # two questions in one
    for k in range(250):
        p = new()
        q = msg((1, 9), (r.randrange(2, 13), msg((1, 1), (2, "SELECT 1"), (3, r.randbytes(9)), (4, r.randrange(3)), (5, 5))))
        b = bytearray(q)
        for z in range(r.randrange(1, 4)):
            b[r.randrange(len(b))] = r.randrange(256)
        if r.randrange(2):
            f = p.frame(2, bytes(b))
        else:
            f = bytearray(p.frame(2, q))
            f[r.randrange(8)] = r.randrange(256)
        try:
            p.s.sendall(f)
            p.s.shutdown(socket.SHUT_WR)
        except OSError:
            pass
        while p.hear() is not None:
            pass
        p.close()
    assert keep.sql("SELECT 41 + 1")[0][0] == 42 and s.p.poll() is None
    s.end()


def together(d):
    """reading does not wait for a change; a question is ended; others are told of a change; what was asked for is changed although the page has gone"""
    s = Service(d)
    p = Page(s)
    p.open("t.vcol", create=True)
    p.sql("CREATE TABLE t (a INT); INSERT INTO t SELECT x FROM generate_series(1, 20000) AS g(x)", CHANGE)
    slow = p.send(QUERY, (1, p.file), (2, "SELECT count(*) FROM t x, t y WHERE x.a + y.a = 7"), CHANGE)
    t = time.monotonic()
    assert p.sql("SELECT count(*) FROM t")[0][0] == 20000 and time.monotonic() - t < 1.5
    assert p.got[slow] == [], "it was not slow"
    p.ask(CANCEL, (1, slow))
    fails_stop = time.monotonic()
    try:
        p.wait(slow)
        raise AssertionError("not ended")
    except Fail:
        assert time.monotonic() - fails_stop < 3
    p.sql("BEGIN; INSERT INTO t VALUES (-1)", CHANGE)
    assert p.sql("SELECT count(*) FROM t WHERE a = -1")[0][0] == 0
    p.sql("ROLLBACK", CHANGE)
    q = Page(s, secret=p.secret)
    q.open("t.vcol")
    q.ask(LOOK, (1, q.file), (2, 1))
    time.sleep(0.8)
    assert not q.told
    p.sql("INSERT INTO t VALUES (-2)", CHANGE)
    t = time.monotonic()
    while not q.told:
        q.ask(CANCEL, (1, 0))
        time.sleep(0.02)
        assert time.monotonic() - t < 3
    assert one(one(q.told[0], 11), 1) == q.file
    def said():
        """the tables of all notices so far, and whether there was anything else"""
        names, other = set(), 0
        for told in q.told:
            for f, v in read(one(told, 11)):
                if f == 2:
                    names.add((one(v, 1).decode(), one(v, 2).decode()))
                elif f == 3:
                    other = 1
        return names, other

    def after(sql, tables, other=0):
        time.sleep(0.6)
        q.ask(CANCEL, (1, 0))
        q.told.clear()
        p.sql(sql, CHANGE)
        t = time.monotonic()
        while said() != ({("main", x) for x in tables}, other):
            q.ask(CANCEL, (1, 0))
            time.sleep(0.02)
            assert time.monotonic() - t < 4, (sql, said())
    assert said() == ({("main", "t")}, 0), said()
    after("CREATE TABLE u (a INT PRIMARY KEY); CREATE TABLE w (a INT)", ["u", "w"])
    after("INSERT INTO u VALUES (1)", ["u"])
    after("UPDATE u SET a = 2", ["u"])
    after("BEGIN; DELETE FROM u; INSERT INTO w VALUES (1); COMMIT", ["u", "w"])
    after("ALTER TABLE w RENAME TO x", ["w", "x"])
    after("CREATE VIEW v AS SELECT * FROM x", [], 1)
    after("DROP TABLE x", ["x"])
    for k in range(30):
        p.send(QUERY, (1, p.file), (2, "INSERT INTO t VALUES (%d)" % (-100 - k)), CHANGE)
    p.ask(LIST)
    p.close()
    t = time.monotonic()
    while q.sql("SELECT count(*) FROM t WHERE a <= -100")[0][0] != 30:
        time.sleep(0.05)
        assert time.monotonic() - t < 15
    q.ask(CLOSE, (1, q.file))
    fails(-2, q.sql, "SELECT 1")
    s.end()


def ends(d):
    """it ends by itself, and rests when nobody asks"""
    s = Service(d, idle=1)
    p = Page(s)
    p.open("e.vcol", create=True)
    p.sql("CREATE TABLE t (a INT)", CHANGE)
    if os.path.exists("/proc/self/stat"):
        used = lambda: sum(map(int, open("/proc/%d/stat" % s.p.pid).read().rsplit(")", 1)[1].split()[11:13]))
        a = used()
        time.sleep(4)
        assert used() - a <= 2, used() - a
    assert s.p.poll() is None
    p.close()
    said = s.p.communicate(timeout=60)[1]
    assert s.p.returncode == 0 and "Sanitizer" not in said, said[:4000]


def times(d):
    """no test, only with its name: how long a question takes"""
    global check_all
    check_all = False
    s = Service(d)
    p = Page(s)
    p.open("m.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, a TEXT, b INT, c TEXT); INSERT INTO t SELECT x, 'item ' || x % 977, x % 50, 'open' FROM generate_series(1, 200000) AS g(x)", CHANGE)
    no = p.send(QUERY, (1, p.file), (2, "SELECT * FROM t"), (6, 1))
    p.wait(no)

    def run(what, f, n=1500):
        t = []
        for k in range(n):
            a = time.perf_counter()
            f(k)
            t.append((time.perf_counter() - a) * 1000)
        t.sort()
        print("%-34s %.3f ms, 99 of 100 below %.3f" % (what, t[n // 2], t[n * 99 // 100]))
    run("an empty question", lambda k: p.ask(CANCEL, (1, 0)))
    run("through the thread of a file", lambda k: p.ask(PAGE, (1, p.file), (2, no), (3, 0), (4, 1)))
    run("40 rows of a kept result", lambda k: p.ask(PAGE, (1, p.file), (2, no), (3, k * 97), (4, 40)))
    run("SELECT .. LIMIT 200 OFFSET", lambda k: p.ask(QUERY, (1, p.file), (2, "SELECT * FROM t LIMIT 200 OFFSET %d" % (k * 97))), 300)
    if os.path.exists("/proc/self/status"):
        print("memory:", re.search(r"VmRSS:\s*(\d+)", open("/proc/%d/status" % s.p.pid).read()).group(1), "KiB")
    s.end()


def texts(d):
    """the commands of a file: chosen ones, step by step, stopped, and none of them twice"""
    s = Service(d)
    p = Page(s)
    p.open("q.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, n INT)", CHANGE)

    def do(what, ask):
        x = p.ask(DO, (1, p.file), (2, what), (3, json.dumps(ask)), (5, 1))
        return json.loads(one(result(x), 2).decode())

    def text(**ask):
        return do(40, ask)

    def step(**ask):
        return do(37, ask)

    def states():
        return "".join(c["state"][0] for c in text(do="get")["commands"])

    def ids():
        return [int(r[0]) for r in p.sql("SELECT id FROM t ORDER BY id", CHANGE)]

    def ends(r):
        had = {}                                                              # a result is sent once, it can come while the run still goes on
        while True:
            for c in r["commands"]:
                had[c["line"]] = {**had.get(c["line"], {}), **c}
            if r["state"] != "running":
                return {**r, "commands": [had[c["line"]] for c in r["commands"]]}
            r = step(do="look", run=r["run"], seq=r["seq"], ms=5000)
    line = "INSERT INTO t VALUES (%d, 0);\n"
    rev = text(do="save", text="".join(line % k for k in range(1, 6)) + "SELECT count(*) FROM t;\n")["revision"]
    # chosen ones, at once and as a run that is looked at
    r = text(do="run", commands=[4, 2], revision=rev)
    assert r["ok"] and ids() == [2, 4] and states() == "wdwdwa", (r, states())
    fails(-2, lambda: text(do="run", commands=[7]))
    fails(-1, lambda: text(do="run", commands=[]))
    fails(-1, lambda: text(do="save", text="x", commands=[1]))
    fails(-1, lambda: step(do="start", name="main"))                          # a test run takes a text
    fails(-12, lambda: step(do="start", name="main", trial=False, revision=rev))
    r = ends(step(do="start", name="main", trial=False, commands=[1, 2]))
    assert r["reason"] == "end" and [c["line"] for c in r["commands"]] == [1] and ids() == [1, 2, 4] and states() == "ddwdwa", r
    fails(-1, lambda: step(do="start", name="main", trial=False, commands=[1]))
    # one at a time: what was done before it stands still is saved, the rest is not
    r = step(do="start", name="main", trial=False, pause=True)
    assert r["state"] == "paused" and [c["state"] for c in r["commands"]] == ["waiting"] * 3 and ids() == [1, 2, 4], r
    fails(-6, lambda: text(do="run"))
    r = step(do="over", run=r["run"], ms=5000)
    assert r["state"] == "paused" and [c["state"] for c in r["commands"]] == ["ok", "waiting", "waiting"] and ids() == [1, 2, 3, 4], r
    r = step(do="stop", run=r["run"])
    assert r["state"] == "done" and r["reason"] == "stopped" and ids() == [1, 2, 3, 4] and states() == "ddddwa", (r, states())
    r = ends(step(do="start", name="main", trial=False))
    assert r["reason"] == "end" and r["commands"][-1]["rows"] == [[5]] and states() == "ddddda", r
    # "clear" and back again: nothing is carried out a second time
    was = text(do="get")
    rev = text(do="clear", revision=was["revision"])["revision"]
    assert states() == "a"
    text(do="save", text=was["text"], revision=rev, done=[c["number"] for c in was["commands"] if c["state"] == "done"])
    assert text(do="get")["text"] == was["text"] and states() == "ddddda" and text(do="run")["ok"] and ids() == [1, 2, 3, 4, 5]
    # a mistake, in rows that go together: those before it are saved, those behind it wait
    text(do="save", text="".join(line % k for k in (6, 7, 7, 8)))
    r = ends(step(do="start", name="main", trial=False))
    assert r["reason"] == "error" and [c["state"] for c in r["commands"]] == ["ok", "ok", "error", "waiting"] and "error" in step(do="look", run=r["run"], seq=0)["commands"][2], r
    assert states() == "ddww" and ids()[-1] == 7
    # BEGIN .. COMMIT is one thing: chosen by a part of it, and gone when it is stopped inside
    text(do="save", text="SELECT 1;\nBEGIN;\n" + line % 20 + line % 21 + "COMMIT;\n" + line % 22)
    r = step(do="start", name="main", trial=False, commands=[3], breaks=[{"line": 4}], ms=5000)
    assert r["state"] == "paused" and r["reason"] == "breakpoint" and [c["state"] for c in r["commands"]] == ["ok", "ok", "waiting", "waiting"], r
    r = step(do="stop", run=r["run"])
    assert [c["state"] for c in r["commands"]].count("ok") == 0 and ids()[-1] == 7 and states() == "awwwww", (r, states())
    r = ends(step(do="start", name="main", trial=False, commands=[3]))
    assert r["reason"] == "end" and ids()[-2:] == [20, 21] and states() == "addddw", (r, states())
    # USE counts for a chosen command behind it
    p.sql("CREATE DATABASE other; CREATE TABLE other.o (id INT)", CHANGE)
    text(do="save", text="INSERT INTO t VALUES (99, 0);\nUSE other;\nINSERT INTO o VALUES (1);\n")
    r = ends(step(do="start", name="main", trial=False, commands=[3]))
    assert r["reason"] == "end" and len(p.sql("SELECT * FROM other.o", CHANGE)) == 1 and states() == "wad", (r, states())
    # into a program, for real
    p.sql("CREATE PROCEDURE add_two(a INT) BEGIN INSERT INTO t VALUES (a, 1); INSERT INTO t VALUES (a + 1, 1); END;", CHANGE)
    text(do="save", text="CALL add_two(200);\nCREATE FUNCTION f(a INT) RETURNS INT BEGIN RETURN a; END;\n" + line % 300)
    r = step(do="start", name="main", trial=False, pause=True)
    r = step(do="into", run=r["run"], ms=5000)
    assert r["state"] == "paused" and r["calls"][0]["name"] == "add_two", r
    r = ends(step(do="go", run=r["run"], ms=5000))
    assert r["reason"] == "end" and ids()[-3:] == [200, 201, 300] and states() == "ddd", (r, states())
    # many, and stopped in the middle: what is marked as done is exactly what is there
    n = 500
    p.sql("DELETE FROM t", CHANGE)
    text(do="save", text="".join(line % (1000 + k) for k in range(n)))      # none of them was in a text before: those would stay done
    r = step(do="start", name="main", trial=False, rows=0)
    time.sleep(0.4)
    r = step(do="stop", run=r["run"])
    k = states().count("d")
    assert ids() == list(range(1000, 1000 + k)), (k, len(ids()))
    print("        stopped after %d of %d" % (k, n))
    r = ends(step(do="start", name="main", trial=False, rows=0))
    assert r["reason"] == "end" and ids() == list(range(1000, 1000 + n)), r["reason"]
    s.end()


def works(d):                            # long work: files in and out, and stopped
    global check_all
    TAKE, PART, WORK = 20, 21, 22
    s = Service(d)
    p = Page(s)
    p.open("w.vcol", create=True)
    left = lambda: sorted(x for x in os.listdir(d) if ".take-" in x or ".tmp" in x)

    def done(answer):
        v = one(answer[-1], 10, b"")
        return zag(one(v, 1, 0)), json.loads(one(v, 2, b"null") or b"null")

    def send(name, data, cut=1 << 20):
        k = done(p.ask(TAKE, (1, p.file), (2, name), (3, len(data))))[0]
        for z in range(0, len(data), cut):
            p.ask(PART, (1, p.file), (2, k), (3, data[z:z + cut]))
        return k

    def work(what, take=0, path=None, wait=True, **j):
        no = p.send(WORK, (1, p.file), (2, what), (3, take), (4, json.dumps(j)), *([(5, 0), (6, path)] if path else []))
        return done(p.wait(no))[1] if wait else no

    def bad(code, *a, **k):
        try:
            work(*a, **k)
        except Fail as e:
            assert e.code == code and d not in str(e), e
            return e
        raise AssertionError("it went through")
    text = lambda name: open(os.path.join(d, name), encoding="utf-8").read()
    ids = lambda t="t": [x[0] for x in p.sql("SELECT id FROM %s ORDER BY id" % t)]
    # looked at, and into a new table under other names
    csv = "id,name,price,day\n1,Ann,1.5,2026-01-02\n2,\"B, ob\",,2026-01-03\n3,=1+1,2.25,2026-01-04\n".encode()
    k = send("people.csv", csv, 7)
    r = work("look", k)
    assert r["format"] == "csv" and r["rows"] == 3 and [c["name"] for c in r["columns"]] == ["id", "name", "price", "day"] and r["columns"][1]["first"] == "Ann" and r["columns"][0]["type"][0] == "i", r
    cols = [{"from": "id", "to": "id"}, {"from": "name", "to": "who"}, {"from": "price", "to": "price"}]
    assert work("import", k, database="main", table="t", new=True, columns=cols)["rows"] == 3
    assert p.sql("SELECT * FROM t ORDER BY id")[1] == (2, "B, ob", None), p.sql("SELECT * FROM t")
    assert bad(-3, "import", k, database="main", table="t", new=True, columns=cols)
    # added, replaced by the key, and one bad row adds nothing
    p.sql("CREATE TABLE k (id INT PRIMARY KEY, v INT CHECK (v > 0), more TEXT DEFAULT 'x')", CHANGE)
    both = [{"from": "id", "to": "id"}, {"from": "v", "to": "v"}]
    work("import", send("a.csv", b"id,v\n1,1\n2,2\n"), database="main", table="k", columns=both)
    k = send("b.jsonl", b'{"id":2,"v":20}\n{"id":3,"v":30}\n')
    e = bad(e_code(p, "INSERT INTO k VALUES (2, 1, 'x')"), "import", k, database="main", table="k", columns=both)
    assert e.rows and e.rows["faults"][0]["given"] == 0 and ids("k") == [1, 2], (e, e.rows)
    work("import", k, database="main", table="k", columns=both, key="id")
    assert p.sql("SELECT id, v FROM k ORDER BY id") == [(1, 1), (2, 20), (3, 30)]
    e = bad(e_code(p, "INSERT INTO k VALUES (9, -1, 'x')"), "import", send("c.csv", b"id,v\n8,1\n9,-5\n"), database="main", table="k", columns=both)
    assert e.rows["faults"][0]["given"] == 1 and ids("k") == [1, 2, 3], e.rows
    try:
        work("import", send("d.csv", b"id,v\n8,1\n9,many\n"), database="main", table="k", columns=both)
        raise AssertionError("it went through")
    except Fail as e:
        assert e.rows["faults"][0]["given"] == 1 and e.rows["faults"][0]["values"] == {"v": "many"} and ids("k") == [1, 2, 3], (e, e.rows)
    # out
    out = dict(database="main", table="t")
    assert work("export", path="t.csv", format="csv", **out)["rows"] == 3 and text("t.csv").splitlines()[0] == "id,who,price" and "\n3,=1+1," in text("t.csv")
    assert bad(-3, "export", path="t.csv", format="csv", **out)
    work("export", path="t.csv", format="csv", replace=True, escape=True, columns=["who", "id"], where="id > 1", **out)
    assert not os.path.exists(os.path.join(d, "t.csv.lock"))
    assert text("t.csv").splitlines() == ["who,id", '"B, ob",2', "'=1+1,3"], text("t.csv")
    work("export", path="t.jsonl", format="jsonl", **out)
    assert [json.loads(x)["id"] for x in text("t.jsonl").splitlines()] == [1, 2, 3]
    assert work("export", path="q.jsonl", format="jsonl", database="main", sql="SELECT id * 2 AS two FROM t WHERE id < 3 ORDER BY id")["rows"] == 2
    assert [json.loads(x) for x in text("q.jsonl").splitlines()] == [{"two": 2}, {"two": 4}], text("q.jsonl")
    work("export", path="none.csv", format="csv", where="id > 100", **out)
    assert text("none.csv").splitlines() == ["id,who,price"], text("none.csv")
    work("export", path="t.xlsx", format="xlsx", **out)
    k = send("t.xlsx", open(os.path.join(d, "t.xlsx"), "rb").read())
    r = work("look", k)
    assert r["format"] == "xlsx" and r["rows"] == 3 and len(r["sheets"]) == 1, r
    work("export", path="t.vcol", format="vcol", **out)
    work("backup", path="copy.vcol")
    bad(-3, "backup", path="copy.vcol")
    size = os.path.getsize(os.path.join(d, "w.vcol"))
    for path in ("w.vcol", "t.vcol"):    # never a .vcol, also when it is asked for
        bad(-4, "export", path=path, format="vcol", replace=True, **out)
    assert os.path.getsize(os.path.join(d, "w.vcol")) == size
    for path in ("../x.csv", ".x.csv", "/x.csv", "x.sh", "x.vcol"):
        try:
            work("export", path=path, format="csv", **out)
            raise AssertionError(path)
        except Fail:
            pass
    # a dump: out, looked at, and in under another name
    work("export", path="d.sql", format="postgres", database="main", all=True)
    k = send("d.sql", open(os.path.join(d, "d.sql"), "rb").read())
    r = work("look", k)
    assert r["format"] == "dump" and sorted(t["name"] for t in r["databases"][0]["tables"]) == ["k", "t"], r
    assert len(p.sql("SELECT table_name FROM information_schema.tables WHERE table_schema = 'old'")) == 0
    work("import", k, format="postgres", database="old")
    assert ids("old.k") == [1, 2, 3] and ids("old.t") == [1, 2, 3]
    assert work("verify") is not None
    work("vacuum")
    # a view, a table in partitions, every type, and a sheet that comes back
    p.sql("CREATE VIEW few AS SELECT id, who FROM t WHERE id < 3; CREATE TABLE parts (id INT, y INT) PARTITION BY RANGE (y) STEP 10; INSERT INTO parts SELECT x, x FROM generate_series(1, 50) AS g(x)", CHANGE)
    for f in ("csv", "jsonl", "xlsx", "vcol", "postgres", "sqlite", "mysql"):
        end = "sql" if f in ("postgres", "sqlite", "mysql") else f
        assert work("export", path="few_%s.%s" % (f, end), format=f, database="main", table="few")["rows"] == 2, f
        assert work("export", path="parts_%s.%s" % (f, end), format=f, database="main", table="parts")["rows"] == 50, f
    redis = b"".join(b"*3\r\n$3\r\nSET\r\n$2\r\nk%d\r\n$1\r\nv\r\n" % x for x in range(2))
    mongo = b'{"_id": 1, "who": "Ann"}\n{"_id": 2, "who": "Bo"}\n'
    for f, data in [(f, open(os.path.join(d, "few_%s.sql" % f), "rb").read()) for f in ("postgres", "sqlite", "mysql")] + [("redis", redis), ("mongo", mongo)]:      # and in again
        k = send("people.json" if f == "mongo" else "back", data)
        x = work("look", k, format=f)["databases"][0]["tables"]
        assert [t["rows"] for t in x] == [2], (f, x)
        work("import", k, format=f, database="back_" + f)
        assert len(p.sql('SELECT * FROM back_%s."%s"' % (f, x[0]["name"]))) == 2, f
        work("leave", k)
    work("export", path="folder", format="mongo", database="main", table="t")
    assert os.path.isdir(os.path.join(d, "folder")), os.listdir(d)
    p.sql("CREATE TABLE bare (\"a b\" INT, c TEXT); CREATE TABLE bareparts (id INT, y INT) PARTITION BY RANGE (y) STEP 10", CHANGE)      # no rows yet
    work("export", path="all.xlsx", format="xlsx", database="main", all=True)
    k = send("all.xlsx", open(os.path.join(d, "all.xlsx"), "rb").read())
    sheets = work("look", k)["sheets"]
    names = [x if isinstance(x, str) else x["name"] for x in sheets]
    assert {"k", "t", "bare", "bareparts"} <= set(names), sheets
    assert [x["name"] for x in work("look", k, sheet="bare")["columns"]] == ["a b", "c"]
    assert work("look", k, sheet="k")["rows"] == 3
    work("import", k, database="main", table="again", new=True, sheet="k", columns=both)
    assert ids("again") == [1, 2, 3]
    work("leave", k)
    # stopped: nothing is there. What waits can be taken out
    check_all = False
    n = 1500000
    big = ("id,v,name\n" + "".join("%d,%d,row %d of many\n" % (x, x % 977, x * 7919 % n) for x in range(n))).encode()
    all3 = both + [{"from": "name", "to": "name"}]
    k = send("big.csv", big)
    before = p.sql("SELECT count(*) FROM k")
    t = time.monotonic()
    a = work("import", k, wait=False, database="main", table="big", new=True, columns=all3)
    b = work("verify", wait=False)
    p.ask(CANCEL, (1, b))
    time.sleep(0.1)
    p.ask(CANCEL, (1, a))
    for no in (a, b):
        try:
            p.wait(no)
            raise AssertionError("it was not stopped")
        except Fail as e:
            assert "stopped" in str(e), e
    print("        stopped after %.2f s" % (time.monotonic() - t))
    assert not p.sql("SELECT table_name FROM information_schema.tables WHERE table_name = 'big'") and p.sql("SELECT count(*) FROM k") == before
    ends = {}
    for k10 in range(0, 60, 6):          # at any moment: what is said is what is there
        a = work("import", k, wait=False, database="main", table="cut%d" % k10, new=True, columns=all3)
        time.sleep(k10 / 100)
        p.ask(CANCEL, (1, a))
        t = time.monotonic()
        try:
            p.wait(a)
            there = 1
        except Fail as e:
            assert "stopped" in str(e), e
            there = 0
            ends[k10 * 10] = round(1000 * (time.monotonic() - t))
        assert len(p.sql("SELECT table_name FROM information_schema.tables WHERE table_name = 'cut%d'" % k10)) == there
        if there:
            p.sql("DROP TABLE cut%d" % k10, CHANGE)
    print("        ms from the stop to the end, by the moment of the stop:", ends)
    assert len(ends) > 2 and max(ends.values()) < 1500, ends
    # a reader is not held up, and it is told how far it is
    t = time.monotonic()
    a = work("import", k, wait=False, database="main", table="big", new=True, columns=all3)
    p.sql("SELECT count(*) FROM k")
    quick = time.monotonic() - t
    p.wait(a)
    print("        %d rows in %.2f s, a question meanwhile %.3f s" % (n, time.monotonic() - t, quick))
    assert p.sql("SELECT count(*) FROM big") == [(n,)]
    no = work("export", path="big.csv", wait=False, format="csv", database="main", table="big")
    said = [one(m, 20) for m in p.wait(no)]
    at = [one(x, 2, 0) for x in said if x is not None and one(x, 1) == b"write"]
    assert at == sorted(at) and any(0 < x < n for x in at), at
    assert open(os.path.join(d, "big.csv"), "rb").read() == big
    for pause in (0.2, 0.1, 0.05, 0.02, 0.01, 0, 0, 0):      # a quick computer has written all of it before the stop comes: then sooner
        no = work("export", path="half.csv", wait=False, format="csv", database="main", table="big")
        time.sleep(pause)
        p.ask(CANCEL, (1, no))
        try:
            p.wait(no)
        except Fail as e:
            assert "stopped" in str(e), e
            break
        assert open(os.path.join(d, "half.csv"), "rb").read() == big      # not stopped: then it is whole
        os.remove(os.path.join(d, "half.csv"))
    else:
        raise AssertionError("it was not stopped")
    assert not os.path.exists(os.path.join(d, "half.csv"))
    check_all = True
    # what is not whole is not read, and nothing is left behind
    fails(-11, p.ask, TAKE, (1, p.file), (2, "x.csv"), (3, 100))      # so many at once, no more
    work("leave", k)
    bad(-2, "look", k)
    k = done(p.ask(TAKE, (1, p.file), (2, "x.csv"), (3, 100)))[0]
    p.ask(PART, (1, p.file), (2, k), (3, b"id\n1\n"))
    bad(-2, "look", k)
    fails(e_code(p, None), p.ask, PART, (1, p.file), (2, k), (3, b"y" * 200))
    fails(-7, p.ask, TAKE, (1, p.file), (2, "x.csv"), (3, 1 << 60))      # more than the disk has
    assert left() or hasattr(p, "at"), "the files that came in lie beside the database"      # at: app_net.py, where they are not
    p.ask(CLOSE, (1, p.file))
    t = time.monotonic()
    while left() and time.monotonic() - t < 10:
        time.sleep(0.05)
    assert not left(), left()
    s.end()


class Work:                              # long work of one page, also what a page asks that comes back
    def __init__(self, p):
        self.p = p

    def done(self, answer):
        v = one(answer[-1], 10, b"")
        return zag(one(v, 1, 0)), json.loads(one(v, 2, b"null") or b"null")

    def send(self, name, *files, cut=1 << 20):      # files: (path, bytes) of a folder, or the bytes of one file
        folder = isinstance(files[0], tuple)
        data = b"".join(x[1] for x in files) if folder else files[0]
        k = self.done(self.p.ask(20, (1, self.p.file), (2, name), (3, len(data)), *([(4, msg((1, a), (2, len(b)))) for a, b in files] if folder else [])))[0]
        for z in range(0, len(data), cut):
            self.p.ask(21, (1, self.p.file), (2, k), (3, data[z:z + cut]))
        return k

    def begin(self, what, take=0, path=None, note=None, **j):
        return self.p.send(22, (1, self.p.file), (2, what), (3, take), (4, json.dumps(j)), *([(5, 0), (6, path)] if path else []), *([(7, json.dumps(note))] if note else []))

    def do(self, *a, **k):
        return self.done(self.p.wait(self.begin(*a, **k)))[1]

    def list(self):
        return [(one(x, 1), json.loads(one(x, 2, b"null")), one(x, 3, 0), one(x, 4, 0)) for f, x in read(one(self.p.ask(23)[-1], 21, b"")) if f == 1]


def refused(f, *a, **k):
    try:
        f(*a, **k)
    except Fail as e:
        return e
    raise AssertionError("it went through")


def same(*names):
    return [{"from": x, "to": x} for x in names]


def types(d):                            # what the columns of a new table become, and values that keep all of their digits
    s = Service(d)
    p = Page(s)
    p.open("y.vcol", create=True)
    w = Work(p)
    kinds = lambda t: {r[0]: r[1] for r in p.sql("SELECT column_name, data_type FROM information_schema.columns WHERE table_name = '%s'" % t)}
    csv = b"zip,price,day,ok,big,n\n01234,1.10,2026-01-02,true,12345678901234567.89,1\n00007,2.255,2026-01-03,false,0.01,2\n,,,,,3\n"
    k = w.send("a.csv", csv)
    look = w.do("look", k)["columns"]
    assert look[0]["type"][0] == "i" and look[0]["first"] == 1234 and look[0]["text"] == "01234" and look[1]["text"] == "1.10", look
    cols = [{"from": "zip", "to": "zip", "type": "TEXT"}, {"from": "price", "to": "price", "type": "DECIMAL(10,3)"}, {"from": "day", "to": "day"}, {"from": "ok", "to": "fine", "type": "BOOLEAN"}, {"from": "big", "to": "big", "type": "DECIMAL(18,2)"}, {"from": "n", "to": "n", "type": "SMALLINT"}]
    refused(w.do, "import", k, database="main", table="bad", new=True, columns=[{"from": "zip", "to": "zip", "type": "INT, x INT"}])
    refused(w.do, "import", k, database="main", table="bad", new=True, columns=[{"from": "zip", "to": "zip", "type": "nothing"}])
    e = refused(w.do, "import", k, database="main", table="bad", new=True, columns=[{"from": "price", "to": "price", "type": "INT"}])
    assert e.rows["faults"][0]["given"] == 0 and e.rows["faults"][0]["values"] == {"price": "1.10"}, (e, e.rows)
    assert not kinds("bad")
    assert w.do("import", k, database="main", table="a", new=True, columns=cols)["rows"] == 3
    r = p.sql("SELECT zip, CAST(price AS TEXT), CAST(day AS TEXT), fine, CAST(big AS TEXT), n FROM a ORDER BY n")
    assert r[0][0] == "01234" and r[1][0] == "00007" and r[2] == (None,) * 5 + (3,), r
    assert r[0][1:3] == ("1.100", "2026-01-02") and r[1][1] == "2.255" and r[0][3] is True and r[1][4] == "0.01", (r, kinds("a"))
    # a table that is there: the text of the file counts, not what it looks like
    p.sql("CREATE TABLE z (zip TEXT, n INT)", CHANGE)
    w.do("import", k, database="main", table="z", columns=same("zip", "n"))
    assert p.sql("SELECT zip FROM z ORDER BY n") == [("01234",), ("00007",), (None,)], p.sql("SELECT * FROM z")
    refused(w.do, "import", k, database="main", table="z", columns=[{"from": "zip", "to": "zip", "type": "TEXT"}])
    # JSON lines: a string is a string, a number may become one, and what is mixed stays JSON
    k = w.send("a.jsonl", b'{"a":"01","b":1,"c":{"x":1}}\n{"a":"2","b":2.5,"c":"s","d":"zero \\u0000 inside"}\n\n{"b":null,"e":7}\n')
    assert [c["type"] for c in w.do("look", k)["columns"]] == ["text", "f8", "json", "text", "i8"], w.do("look", k)
    w.do("import", k, database="main", table="j", new=True, columns=same("a", "b", "c", "d", "e"))
    assert p.sql("SELECT a, b, d, e FROM j") == [("01", 1.0, None, None), ("2", 2.5, "zero \0 inside", None), (None, None, None, 7)], p.sql("SELECT a, b, d, e FROM j")
    w.do("import", k, database="main", table="j2", new=True, columns=[{"from": "a", "to": "a", "type": "INT"}, {"from": "b", "to": "b", "type": "TEXT"}, {"from": "c", "to": "c", "type": "TEXT"}, {"from": "e", "to": "e", "type": "JSON"}])
    assert p.sql("SELECT a, b, c FROM j2") == [(1, "1", '{"x":1}'), (2, "2.5", "s"), (None, None, None)], p.sql("SELECT * FROM j2")
    # a sheet
    w.do("export", path="z.xlsx", format="xlsx", database="main", table="z")
    k = w.send("z.xlsx", open(os.path.join(d, "z.xlsx"), "rb").read())
    w.do("import", k, database="main", table="x", new=True, columns=[{"from": "n", "to": "n", "type": "TEXT"}, {"from": "zip", "to": "zip"}])
    assert p.sql("SELECT n, zip FROM x ORDER BY n") == [("1", "01234"), ("2", "00007"), ("3", None)], p.sql("SELECT * FROM x")
    # names only, and a file with nothing in it
    w.do("import", w.send("e.csv", b"id,v\n"), database="main", table="none", new=True, columns=[{"from": "id", "to": "id", "type": "INT"}, {"from": "v", "to": "v"}])
    assert p.sql("SELECT * FROM none") == [] and set(kinds("none")) == {"id", "v"}
    refused(w.do, "look", w.send("e.jsonl", b"\n\n"), format="jsonl")
    s.end()


def keys(d):                             # rows with the same key replace the old ones, also when the key has several columns
    s = Service(d)
    p = Page(s)
    p.open("k.vcol", create=True)
    w = Work(p)
    p.sql("CREATE TABLE o (shop TEXT, no INT, v TEXT DEFAULT 'none', PRIMARY KEY (shop, no)); INSERT INTO o VALUES ('a', 1, 'old'), ('a', 2, 'old'), ('b', 1, 'old')", CHANGE)
    rows_ = lambda t="o": p.sql("SELECT shop, no, v FROM %s ORDER BY shop, no" % t)
    k = w.send("o.csv", b"shop,no,v\na,2,new\nb,2,first\nb,2,last\n")
    refused(w.do, "import", k, database="main", table="o", columns=same("shop", "no", "v"))
    assert len(rows_()) == 3
    w.do("import", k, database="main", table="o", columns=same("shop", "no", "v"), key=["shop", "no"])
    assert rows_() == [("a", 1, "old"), ("a", 2, "new"), ("b", 1, "old"), ("b", 2, "last")], rows_()
    # other rows may point to a row that is replaced; one that does not fit names its row of the file, also behind rows that were left out
    p.sql("CREATE TABLE c (s TEXT, n INT CHECK (n > 0), FOREIGN KEY (s, n) REFERENCES o (shop, no)); INSERT INTO c VALUES ('a', 2)", CHANGE)
    w.do("import", w.send("p.csv", b"shop,no,v\na,2,again\n"), database="main", table="o", columns=same("shop", "no", "v"), key=["shop", "no"])
    assert rows_()[1] == ("a", 2, "again")
    p.sql("CREATE TABLE q (shop TEXT, no INT, v INT CHECK (v > 0), PRIMARY KEY (shop, no))", CHANGE)
    e = refused(w.do, "import", w.send("q.csv", b"shop,no,v\na,1,1\na,1,2\nb,1,3\nb,2,-4\n"), database="main", table="q", columns=same("shop", "no", "v"), key=["shop", "no"])
    assert e.rows["faults"][0]["given"] == 3 and rows_("q") == [], (e, e.rows)
    # a table in partitions, by a key that does not divide it alone
    p.sql("CREATE TABLE r (shop TEXT, no INT, v TEXT, PRIMARY KEY (shop, no)) PARTITION BY RANGE (no) STEP 10; INSERT INTO r SELECT 'a', x, 'old' FROM generate_series(1, 40) AS g(x)", CHANGE)
    w.do("import", w.send("r.csv", b"shop,no,v\na,5,new\na,35,new\na,95,new\n"), database="main", table="r", columns=same("shop", "no", "v"), key=["shop", "no"])
    assert [x[1] for x in rows_("r") if x[2] == "new"] == [5, 35, 95] and len(rows_("r")) == 41, rows_("r")
    # triggers run for it
    p.sql("CREATE TABLE seen (n INT); CREATE TRIGGER t AFTER INSERT ON q FOR EACH ROW BEGIN INSERT INTO seen VALUES (NEW.no); END", CHANGE)
    w.do("import", w.send("q.csv", b"shop,no,v\nz,7,1\nz,8,1\n"), database="main", table="q", columns=same("shop", "no", "v"), key=["shop", "no"])
    assert p.sql("SELECT n FROM seen ORDER BY n") == [(7,), (8,)]
    s.end()


def views(d):                            # files that are no tables: View, Link and Extern
    VIEW, LINK, EXTERN = 33, 34, 35
    OPEN, ASK, CLOSE, KIND, PLAIN = range(1, 6)
    inside = os.path.join(d, "files")
    os.makedirs(os.path.join(inside, "notes"))
    put = lambda name, b: open(os.path.join(inside, name), "wb").write(b)
    get = lambda name: open(os.path.join(inside, name), "rb").read()
    put("notes/a.md", b"# Title\n\nSome *text* with $x^2$.\n")
    put("long.txt", b"".join(b"line %d\n" % k for k in range(200000)))
    put("t.csv", b"id,name\n" + b"".join(b"%d,name %d\n" % (k, k) for k in range(5000)))
    put("p.ppm", b"P6\n4 2\n255\n" + bytes(range(24)))
    put("secret.key", b"32 secret bytes")
    with open(os.path.join(d, "outside.txt"), "w") as x:
        x.write("not for the page")
    subprocess.run([VCOL, "archive", os.path.join(inside, "box.vcol"), "pack", os.path.join(inside, "notes")], check=True, capture_output=True)
    s = Service(inside)
    p = Page(s)

    def done(answer):
        return json.loads(one(one(answer[-1], 10, b""), 2, b"null") or b"null")

    def view(do, *f, q=None):
        return done((q or p).ask(VIEW, (2, do), *f))

    def ask(no, what, *f, q=None, **o):
        return view(ASK, (1, no), (11, json.dumps({"do": what, **o})), *f, q=q)

    def shut(no, force=1):
        view(CLOSE, (1, no), (7, force))
    kind = lambda name: view(KIND, (3, 0), (4, name))["kind"]
    assert [kind(x) for x in ("notes/a.md", "long.txt", "t.csv", "p.ppm")] == ["markdown", "text", "data", "media"]
    assert view(KIND, (3, 0), (4, "box.vcol"), (5, "a.md"))["kind"] == "markdown" and kind("box.vcol") == "vcol"
    assert d not in str(refused(view, KIND, (3, 0), (4, "box.vcol"), (5, "none.md")))
    # Markdown: looked at, changed, saved, and saved under another name
    a = view(OPEN, (1, 1), (3, 0), (4, "notes/a.md"), (7, 1))
    assert a["view"] == 1 and a["kind"] == "markdown" and a["state"]["path"] == "notes/a.md" and a["state"]["folder"] == 0 and d not in json.dumps(a), a
    assert "<em>text</em>" in json.dumps(ask(1, "html"))
    b = view(OPEN, (1, 2), (3, 0), (4, "long.txt"), (7, 1))
    assert b["kind"] == "text" and ask(2, "find", find="line 199999", **{"case": True})
    t = time.monotonic()
    assert "line 100000" in json.dumps(ask(2, "lines", line=100000, count=3))
    assert time.monotonic() - t < 2
    word = lambda no, text, q=None: ask(no, "change", changes=[{"from": [1, 0], "to": [1, 4], "text": text}], q=q)
    word(2, "LINE")
    fails(-12, view, CLOSE, (1, 2))                       # something is not saved
    ask(2, "save")
    assert get("long.txt").startswith(b"LINE 0\nline 1\n") and len(get("long.txt")) == sum(len("line %d\n" % k) for k in range(200000))
    word(2, "Line")
    ask(2, "save", (3, 0), (4, "other.txt"))
    assert get("other.txt").startswith(b"Line 0") and get("long.txt").startswith(b"LINE 0")
    shut(2)
    # a table and a picture
    c = view(OPEN, (1, 3), (3, 0), (4, "t.csv"))
    assert c["kind"] == "data" and "4999" in json.dumps(ask(3, "rows", at=4990, count=20)) and d not in json.dumps(c), c
    m = view(OPEN, (1, 4), (3, 0), (4, "p.ppm"), (7, 1))
    assert (m["state"]["w"], m["state"]["h"]) == (4, 2), m
    ask(4, "turn", degrees=90)
    ask(4, "save", (3, 0), (4, "q.png"))
    assert get("q.png")[16:24] == b"\0\0\0\2\0\0\0\4"
    # bytes, and a file in an archive
    h = view(OPEN, (1, 5), (3, 0), (4, "p.ppm"), (6, "hex"))
    assert h["kind"] == "hex"
    e = view(OPEN, (1, 6), (3, 0), (4, "box.vcol"), (5, "a.md"))
    assert e["kind"] == "markdown" and d not in json.dumps(e), e
    # without a file
    assert "<strong>" in json.dumps(view(PLAIN, (6, "markdown"), (11, json.dumps({"do": "html", "text": "**x**"}))))
    # nothing else of this computer
    away = os.path.join(d, "outside.txt")
    for name in ("../outside.txt", away, "notes/../../outside.txt", "secret.key", "notes", "", "nothing.txt", "a\\..\\b"):
        refused(view, OPEN, (1, 20), (3, 0), (4, name))
        refused(view, KIND, (3, 0), (4, name))
    for f in (1, 7, 1 << 31, 1 << 40):
        refused(view, OPEN, (1, 20), (3, f), (4, "t.csv"))
    for o in ({"path": away}, {"do": "open", "path": away}, {"path": away, "program": "ffmpeg"}):
        try:                                                          # words of its own are for tables only: whatever comes, it is not that file
            r = view(OPEN, (1, 20), (3, 0), (4, "t.csv"), (11, json.dumps(o)))
            assert "not for" not in json.dumps(r) and "4999" in json.dumps(ask(20, "rows", at=4990, count=20)), r
            shut(20)
        except Fail as x:
            assert d not in str(x), x
    refused(ask, 1, "save", path=away)
    refused(ask, 1, "save", (3, 0), (4, "../new.txt"))
    refused(ask, 1, "save", (3, 0), (4, "new.vcol"))
    refused(view, OPEN, (1, 1), (3, 0), (4, "t.csv"))                 # that number is taken
    refused(view, OPEN, (1, 0), (3, 0), (4, "t.csv"))
    refused(ask, 77, "state")
    refused(view, ASK, (1, 1), (11, "no json"))
    refused(view, ASK, (1, 1), (11, "[" * 5000))
    refused(view, 99)
    refused(view, PLAIN, (6, "markdown"), (11, json.dumps({"do": "html", "path": away})))
    for k in range(200):                                              # noise
        try:
            p.ask(VIEW, *[(random.randrange(1, 14), random.choice((random.randrange(1 << 40), os.urandom(9)))) for _ in range(random.randrange(6))])
        except Fail:
            pass
    assert "<em>text</em>" in json.dumps(ask(1, "html")) and not os.path.exists(os.path.join(d, "new.txt"))
    # another page has views of its own
    q = Page(s, secret=p.secret)
    refused(ask, 1, "state", q=q)
    view(OPEN, (1, 1), (3, 0), (4, "t.csv"), q=q)
    # two pages change one file: the second one is told
    view(OPEN, (1, 2), (3, 0), (4, "other.txt"), (7, 1), q=q)
    view(OPEN, (1, 8), (3, 0), (4, "other.txt"), (7, 1))
    word(2, "ONE!", q)
    ask(2, "save", q=q)
    word(8, "TWO!")
    refused(ask, 8, "save")
    assert get("other.txt").startswith(b"ONE! 0")
    shut(8)
    # too many
    n = 0
    for k in range(100, 140):
        try:
            view(OPEN, (1, k), (3, 0), (4, "notes/a.md"), q=q)
            n += 1
        except Fail as x:
            assert "close one first" in str(x), x
    assert n == 30, n
    q.close()                                                         # with all of it open
    # other programs
    link = lambda *f: done(p.ask(LINK, *f))
    assert isinstance(link((2, 1), (6, "a.png"))["apps"], list) and link((2, 3)) == []
    refused(link, (2, 4), (8, "0123456789abcdef"))
    refused(link, (2, 2), (1, 0), (3, "../outside.txt"), (5, "system:usual"))
    r = done(p.ask(EXTERN, (2, 1)))
    assert [x["name"] for x in r] == ["LibreOffice", "FFmpeg", "Git"] and not any(x["on"] for x in r), r
    refused(p.ask, EXTERN, (1, 2), (2, 5), (3, 0), (4, "../outside.txt"))
    refused(p.ask, EXTERN, (1, 1), (2, 8), (3, 0), (4, "t.csv"))       # it is not switched on
    # many questions at once come back in their order; then the page goes in the middle of it
    no = [p.send(VIEW, (2, ASK), (1, 3), (11, json.dumps({"do": "rows", "at": k, "count": 1}))) for k in range(40)]
    assert all("name %d" % k in json.dumps(done(p.wait(x))) for k, x in enumerate(no))
    for k in range(30):
        p.send(VIEW, (2, ASK), (1, 1), (11, '{"do":"html"}'))
    p.close()


def search(d):                           # Search: patterns in files, archives, file systems and tables; and what the page may not
    inside = os.path.join(d, "files")
    os.makedirs(os.path.join(inside, "logs"))
    at = lambda *n: os.path.join(inside, *n)
    run = lambda *a: subprocess.run([VCOL, *a], check=True, capture_output=True)
    with open(at("logs", "a.log"), "w") as x:
        x.write("".join("line %d %s\n" % (k, "needle" if k % 100 == 7 else "hay") for k in range(3000)))
    with open(at("t.csv"), "w") as x:
        x.write("id,note\n1,hay\n2,needle\n")
    with open(at("secret.key"), "w") as x:
        x.write("needle needle needle needle nee")
    with open(os.path.join(d, "outside.txt"), "w") as x:
        x.write("needle outside")
    run("import", at("t.csv"), at("t.vcol"))
    run("archive", at("b.vcol"), "pack", at("logs"))
    run("fs", at("f.vcol"), "make")
    run("fs", at("f.vcol"), "put", at("logs", "a.log"), "/a.log")
    s = Service(inside)
    p = Page(s)

    def ask(of, name_=None, **o):
        path = name_
        o.setdefault("do", "find")
        o.setdefault("pattern", "needle")
        return json.loads(one(one(p.ask(38, (1, of), (2, 0), *([(3, path)] if path else []), (4, json.dumps(o)))[-1], 10, b""), 2))
    a = ask(1, "logs/a.log")
    assert len(a["hits"]) == 30 and a["hits"][0]["path"] == "logs/a.log" and a["hits"][0]["line"] == 8 and d not in json.dumps(a), a["hits"][:2]
    some, go = [], {}
    while go is not None:
        r = ask(1, "logs/a.log", most=7, **({"next": go} if go else {}))
        some += r["hits"]
        go = r["next"]
    assert some == a["hits"]
    for of, name, n in ((2, "b.vcol", 30), (3, "f.vcol", 30), (4, "t.vcol", 1)):
        r = ask(of, name)
        assert len(r["hits"]) == n and d not in json.dumps(r), r
    assert ask(0, do="replace", pattern="(a)(b)", text="ab", **{"with": "$2$1"})["text"] == "ba" and not ask(0, do="check", pattern="(")["good"]
    away = os.path.join(d, "outside.txt")
    for name in ("../outside.txt", away, "secret.key", "logs", "none"):
        assert d not in str(refused(ask, 1, name))
    for o in ({"path": away}, {"archive": away}, {"disk": away}, {"table": away}, {"on": "x"}):
        refused(ask, 1, "logs/a.log", **o)
    refused(ask, 0, **{"table": away})
    refused(ask, 5, "t.vcol")
    refused(ask, 2, "t.csv")
    refused(ask, 1, "logs/a.log", bytes=0)
    refused(ask, 1, "logs/a.log", next={"path": 5})
    for k in range(150):                                              # noise
        try:
            p.ask(38, *[(random.randrange(1, 6), random.choice((random.randrange(5), os.urandom(9), b'{"do":"find","pattern":"a"}'))) for _ in range(random.randrange(6))])
        except Fail:
            pass
    assert len(ask(1, "logs/a.log")["hits"]) == 30
    p.close()


def folder(d):                           # a folder of mongodump
    import struct as st
    doc = lambda n: (lambda b: st.pack("<i", len(b) + 5) + b + b"\0")(b"\x10_id\0" + st.pack("<i", n) + b"\x02who\0" + st.pack("<i", 4) + b"Ann\0")
    s = Service(d)
    p = Page(s)
    p.open("m.vcol", create=True)
    w = Work(p)
    files = [("shop/orders.bson", b"".join(doc(x) for x in range(500))), ("shop/orders.metadata.json", b'{"indexes":[]}'), ("shop/empty.bson", b""), ("shop/people.bson", doc(1) + doc(2))]
    k = w.send("dump", *files, cut=1000)
    r = w.do("look", k)
    t = {x["name"]: x["rows"] for x in r["databases"][0]["tables"]}
    assert r["databases"][0]["name"] == "shop" and t["orders"] == 500 and t["people"] == 2, r
    w.do("import", k, database="taken")
    assert p.sql("SELECT count(*) FROM taken.orders") == [(500,)]
    k = w.send("dump", *files, ("more/things.bson", doc(3)))
    assert {x["name"] for x in w.do("look", k)["databases"]} == {"shop", "more"}
    w.do("import", k)
    assert p.sql("SELECT count(*) FROM shop.orders") == [(500,)] and p.sql("SELECT count(*) FROM more.things") == [(1,)]
    refused(w.do, "look", k, format="csv")
    for path in ("../x.bson", "/x.bson", "a//b.bson", "a/../../b.bson", ".x", "a/b/c/d/e.bson", "", "a\\b.bson"):
        refused(w.send, "dump", (path, b"x"))
    refused(w.send, "dump", ("a.bson", b"x"), ("a.bson", b"y"))       # twice
    refused(p.ask, 20, (1, p.file), (2, "dump"), (3, 5), (4, msg((1, "a.bson"), (2, 4))))
    s.end()
    assert not [x for x in os.listdir(d) if ".take-" in x], os.listdir(d)


def pieces(d):                           # a file larger than one piece: the same table as when it is read at once, and nothing when its end is bad
    s = Service(d)
    p = Page(s)
    p.open("p.vcol", create=True)
    w = Work(p)
    n = 1200000
    lines = ["%d,%s,%s,name %d of many people\n" % (x, "" if x % 5 == 0 else x / 4, "2026-01-%02d" % (x % 28 + 1), x) for x in range(n)]
    lines[-1] = "%d,x1,2026-01-01,\"the, last\"\n" % (n - 1)      # only the last row says that v is a text
    csv = ("id,v,day,name\n" + "".join(lines)).encode()
    assert len(csv) > 40 << 20
    k = w.send("p.csv", csv)
    r = w.do("look", k)
    assert r["rows"] == n and [c["type"] for c in r["columns"]] == ["i8", "text", "datetime", "text"], r
    t = time.monotonic()
    assert w.do("import", k, database="main", table="p", new=True, columns=same("id", "v", "day", "name"))["rows"] == n
    print("        %d MB in pieces: %.2f s" % (len(csv) >> 20, time.monotonic() - t))
    assert p.sql("SELECT count(*), count(DISTINCT id), count(v), min(id), max(id) FROM p") == [(n, n, n - (n + 4) // 5, 0, n - 1)]
    assert p.sql("SELECT v, name FROM p WHERE id IN (1, %d) ORDER BY id" % (n - 1)) == [("0.25", "name 1 of many people"), ("x1", "the, last")]
    p.sql("CREATE TABLE q (id INT PRIMARY KEY, v FLOAT, day DATE); INSERT INTO q VALUES (-1, 1, NULL)", CHANGE)
    e = refused(w.do, "import", k, database="main", table="q", columns=same("id", "v", "day"))
    assert e.rows["faults"][0]["given"] == n - 1 and e.rows["faults"][0]["values"] == {"v": "x1"} and p.sql("SELECT count(*) FROM q") == [(1,)], (e, e.rows)
    csv = csv.replace(b",x1,", b",9,").replace(b"%d,9," % (n - 1), b"0,9,")      # the key of the first row once more, a piece later
    k = w.send("p.csv", csv)
    e = refused(w.do, "import", k, database="main", table="q", columns=same("id", "v", "day"))
    assert e.rows["faults"][0]["given"] == n - 1 and p.sql("SELECT count(*) FROM q") == [(1,)], (e, e.rows)
    w.do("import", k, database="main", table="q", columns=same("id", "v", "day"), key="id")
    assert p.sql("SELECT count(*) FROM q") == [(n,)] and p.sql("SELECT v FROM q WHERE id = 0") == [(9.0,)]
    e = refused(w.do, "look", w.send("p.csv", csv + b"1,2\n"))
    assert "row %d has 2 fields" % (n + 2) in str(e), e
    e = refused(w.do, "look", w.send("p.csv", csv + b"1,2,3,\"open\n"))
    assert "unclosed quote in row %d" % (n + 2) in str(e), e
    s.end()


def stay(d):                             # work goes on without its page, and is found again
    run = {"VCOL_RUN_DIR": os.path.join(d, "run")}
    files = os.path.join(d, "files")
    os.mkdir(files)
    s = Service(files, idle=2, env=run)
    p = Page(s)
    p.open("s.vcol", create=True)
    w = Work(p)
    n = 2500000
    csv = ("id,v,name\n" + "".join("%d,%d,row %d of many\n" % (x, x % 977, x * 7919 % n) for x in range(n))).encode()
    k = w.send("big.csv", csv)
    cols = same("id", "v", "name")
    w.begin("import", k, database="main", table="one", new=True, columns=cols, note={"id": "a", "name": "Import one"})
    w.begin("import", k, database="main", table="two", new=True, columns=cols, note={"id": "b", "name": "Import two \x1b[31m"})
    w.begin("export", path="none.csv", format="csv", database="main", table="missing", note={"id": "c", "name": "Export"})
    w.begin("look", k, format="jsonl")
    assert [(x[1]["id"], x[2]) for x in w.list()] == [("a", 1), ("b", 1), ("c", 1)], w.list()
    p.close()
    time.sleep(0.2)
    q = Page(s, secret=p.secret)         # it comes back
    v = Work(q)
    t = time.monotonic()
    while any(x[2] for x in v.list()) and time.monotonic() - t < 5:
        time.sleep(0.02)
    l = v.list()
    assert [x[1]["id"] for x in l] == ["a", "b", "c"], l
    a = q.send(24, (1, l[0][0]))
    fails(-6, Page(s, secret=p.secret).ask, 24, (1, l[0][0]))
    assert v.done(q.wait(a))[1]["rows"] == n
    fails(-2, q.ask, 24, (1, l[0][0]))   # it was heard
    b = q.send(24, (1, l[1][0]))
    q.ask(CANCEL, (1, b))
    assert "stopped" in str(refused(q.wait, b))
    e = refused(q.ask, 24, (1, l[2][0]))
    assert "missing" in str(e), e
    assert v.list() == []
    q.open("s.vcol")
    assert q.sql("SELECT count(*) FROM one") == [(n,)] and not q.sql("SELECT table_name FROM information_schema.tables WHERE table_name = 'two'")
    # nobody is there: the service stays until it is done and for a while longer, and vcol app finds it
    w = Work(q)
    k = w.send("big.csv", csv)
    w.begin("import", k, database="main", table="three", new=True, columns=cols, note={"id": "d", "name": "Import three"})
    q.close()
    door = lambda: [x for x in os.listdir(run["VCOL_RUN_DIR"]) if x.startswith("app-")] if os.path.isdir(run["VCOL_RUN_DIR"]) else []
    t = time.monotonic()
    while not door() and time.monotonic() - t < 5:
        time.sleep(0.05)
    f = os.path.join(run["VCOL_RUN_DIR"], door()[0])
    assert os.stat(f).st_mode & 0o77 == 0
    word = open(f).read().split()[1]
    for a in (s.get("/again/" + "0" * 64), s.get("/again/" + word, extra="Origin: http://%s\r\n" % s.host), s.get("/again/" + word, host="localhost:%d" % s.port), s.get("/again/")):
        assert re.match(rb"HTTP/1.1 40[34] ", a) and not re.search(rb"[0-9a-f]{32}", a), a
    t, line = time.monotonic(), ""
    while "Import three" not in line:    # the end is told at the terminal, as nobody else is there
        line = s.p.stderr.readline()
        assert line, "it has ended"
    assert line.endswith("Import three: done\n"), line
    time.sleep(max(2.5, 4 - time.monotonic() + t))      # longer than it waits for a page when nothing is open
    assert s.p.poll() is None
    r = subprocess.run([VCOL, "app", files], capture_output=True, text=True, timeout=20, env={**os.environ, **run})
    assert not r.returncode and r.stdout.startswith("http://%s/#" % s.host) and "still there" in r.stderr, r
    z = Page(s, code=r.stdout.strip().split("#")[1])
    v = Work(z)
    l = v.list()
    assert len(l) == 1 and l[0][1] == {"id": "d", "name": "Import three"}, l
    assert v.done(z.wait(z.send(24, (1, l[0][0]))))[1]["rows"] == n
    t = time.monotonic()
    while door() and time.monotonic() - t < 5:
        time.sleep(0.05)
    assert not door()
    z.close()
    said = s.p.communicate(timeout=20)[1]      # nothing is left to hear: it ends as always
    assert s.p.returncode == 0 and "\x1b" not in said, (s.p.returncode, said)
    assert not [x for x in os.listdir(files) if ".take-" in x], os.listdir(files)
    # the end of the service ends the work, and nothing of it is there
    s = Service(files, env=run)
    p = Page(s)
    p.open("s.vcol")
    w = Work(p)
    w.begin("import", w.send("big.csv", csv), database="main", table="four", new=True, columns=cols, note={"id": "e", "name": "Import four"})
    p.close()
    time.sleep(0.3)
    s.end()
    assert not [x for x in os.listdir(files) if ".take-" in x], os.listdir(files)
    s = Service(files, env=run)
    p = Page(s)
    p.open("s.vcol")
    assert not p.sql("SELECT table_name FROM information_schema.tables WHERE table_name = 'four'")
    assert p.sql("SELECT count(*) FROM three") == [(n,)]
    s.end()


def limits(d):                           # long work has the rights of who is signed in
    WORK = 22
    s = Service(d)
    p = Page(s)
    p.open("g.vcol", create=True)
    p.sql("CREATE TABLE open (id INT); INSERT INTO open VALUES (1), (2); CREATE TABLE secret (id INT); INSERT INTO secret VALUES (7); CREATE DATABASE other; CREATE TABLE other.o (id INT)", CHANGE)
    p.sql("CREATE USER boss PASSWORD 'long enough 1'; GRANT ALL, GRANT ON * TO boss", CHANGE)
    p.sql("CREATE USER ann PASSWORD 'long enough 2'; GRANT SELECT ON open TO ann", CHANGE)
    r = subprocess.run([VCOL, "sql", os.path.join(d, "g.vcol"), "SET RIGHTS passwords"], capture_output=True, text=True)
    assert not r.returncode, r.stderr
    p.close()

    def page(user, word):
        q = Page(s, secret=p.secret)
        q.open("g.vcol")
        for change in (0, 1):
            q.ask(DO, (1, q.file), (2, 29), (3, user), (4, word), (5, change))
        return q

    def work(q, what, path=None, take=0, **j):
        v = one(q.wait(q.send(WORK, (1, q.file), (2, what), (3, take), (4, json.dumps(j)), *([(5, 0), (6, path)] if path else [])))[-1], 10, b"")
        return json.loads(one(v, 2, b"null") or b"null")

    def send(q, name, data):
        k = zag(one(one(q.ask(20, (1, q.file), (2, name), (3, len(data)))[-1], 10), 1))
        q.ask(21, (1, q.file), (2, k), (3, data))
        return k
    csv, both = b"id\n9\n", [{"from": "id", "to": "id"}]
    q = page("ann", "long enough 2")
    assert work(q, "export", "ann.csv", format="csv", database="main", table="open")["rows"] == 2
    assert work(q, "export", "ann.sql", format="postgres", database="main", table="open")["rows"] == 2
    assert b"secret" not in open(os.path.join(d, "ann.sql"), "rb").read()
    no = [dict(format=f, database="main", table="secret") for f in ("csv", "vcol", "postgres", "xlsx")] + [dict(format=f, database="main", all=True) for f in ("vcol", "postgres", "xlsx")]
    no += [dict(format="csv", database="main", table="secret", where="id > 0"), dict(format="csv", database="main", sql="SELECT * FROM secret"), dict(format="csv", database="main", table="open", where="id IN (SELECT id FROM secret)")]
    for j in no:
        path = "no." + {"postgres": "sql"}.get(j["format"], j["format"])
        fails(-4, lambda: work(q, "export", path, **j))
        assert not os.path.exists(os.path.join(d, path)), j
    fails(-4, work, q, "backup", "no.vcol")
    fails(-4, lambda: work(q, "import", take=send(q, "a.csv", csv), database="main", table="open", columns=both))
    fails(-4, lambda: work(q, "import", take=send(q, "a.csv", csv), database="main", table="mine", new=True, columns=both))
    fails(-4, lambda: work(q, "import", take=send(q, "a.sql", b"CREATE TABLE z (id INT);\nINSERT INTO z VALUES (1);\n"), database="z"))
    q.close()
    q = Page(s, secret=p.secret)         # nobody is signed in: on this computer that is the account the file belongs to. Over a server: from_afar in app_file.py
    q.open("g.vcol")
    assert work(q, "export", "own.csv", format="csv", database="main", table="secret")["rows"] == 1
    q.close()
    q = page("boss", "long enough 1")
    work(q, "import", take=send(q, "a.csv", csv), database="main", table="open", columns=both)
    work(q, "backup", "all.vcol")
    assert q.sql("SELECT id FROM open ORDER BY id") == [(1,), (2,), (9,)]
    print("        in the folder:", sorted(os.listdir(d)))
    s.end()


HISTORY = 29


def story(p, do=4, **j):                 # 1 state, 2 on, 3 off, 4 the list
    return json.loads(one(one(p.ask(HISTORY, (1, p.file), (2, do), *([(3, json.dumps(j))] if j else []))[-1], 10), 2, b"null"))


def autosave(d):                         # when waiting changes are saved: the page passes it on
    p = Page(Service(d))
    p.open("s.vcol", create=True)

    def times(**j):
        return json.loads(one(one(p.ask(32, (1, p.file), *([(2, json.dumps(j))] if j else []))[-1], 10), 2, b"null"))
    first = times()
    assert first["on"] and first["after_ms"] == 1000 and first["own"] is False and first["kept"] == "default" and "path" not in first, first
    x = times(do="set", after_ms=3000, every_ms=0)
    assert x == {"on": True, "after_ms": 3000, "every_ms": 0, "own": True, "kept": "file"} and times() == x, x
    assert times(do="off")["on"] is False and times(do="reset") == first
    refused(lambda: times(do="set", after_ms=5))
    refused(lambda: times(do="show", path="/etc/passwd"))


def history(d):                          # on, off, the list, going back and forth, and who may see it
    s = Service(d, env={"USER": ""})        # a service has no such name: then it is that of the account
    p = Page(s)
    p.open("h.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, a TEXT)", CHANGE)
    assert story(p, 1) == {"on": False, "exists": False}
    refused(story, p)                    # there is none
    x = story(p, 2, most=300)
    assert x["on"] and x["most"] == 300 and x["index_bytes"] == 2 and os.path.exists(os.path.join(d, "Config.vcol")) and not os.path.exists(os.path.join(d, "h.vcol.hist")), x
    assert "path" not in x and d not in json.dumps(x), x
    refused(story, p, 2, most=1)
    refused(lambda: story(p, 1, path="/etc/passwd"))
    refused(lambda: story(p, 4, path="/etc/passwd"))
    refused(lambda: story(p, 9))
    p.sql("INSERT INTO t VALUES (1, 'x'), (2, 'y'), (3, 'z')", CHANGE)
    p.sql("UPDATE t SET a = 'secret text' WHERE id = 2 KEEP VERSION", CHANGE)
    p.sql("DELETE FROM t WHERE id = 1 KEEP VERSION", CHANGE)
    e = story(p, without_cleanup=True)["entries"]
    assert [x["how"] for x in e] == ["SQL DELETE", "SQL UPDATE", "SQL INSERT", "switched on"], e
    assert e[0]["host"] and e[0]["host"] != "network" and e[0]["who"], e[0]
    c = e[1]["changes"][0]
    assert c["ops"] == ["update"] and c["table"] == "t" and c["database"] == "main" and c["rows"] == "1" and c["columns"] == "a" and c["count"] == 1 and c["version"] == 1, c
    assert "secret text" not in json.dumps(e) and d not in json.dumps(e)
    assert len(story(p, kind="delete")["entries"]) == 1 and len(story(p, table="none")["entries"]) == 0
    x = story(p, limit=2, without_cleanup=True)
    assert len(x["entries"]) == 2 and x["more"] and story(p, limit=2, skip=2, without_cleanup=True)["entries"] == e[2:4]
    assert story(p, **{"from": e[1]["at"], "to": e[1]["at"]})["entries"] == [e[1]]
    # back, and what was there before that is kept too
    for do in (1, 2):
        assert d not in json.dumps(story(p, do))
    v = [x[0] for x in p.sql("SHOW VERSIONS FROM t")]
    assert v == [1, 2]
    now = p.sql("SELECT * FROM t ORDER BY id")
    p.sql("RESTORE TABLE t TO VERSION 1 KEEP VERSION 'before going back'", CHANGE)
    assert p.sql("SELECT * FROM t ORDER BY id") == [(1, "x"), (2, "y"), (3, "z")]
    v = p.sql("SHOW VERSIONS FROM t")
    assert v[-1][0] == 3 and v[-1][5] == "before going back", v
    p.sql("RESTORE TABLE t TO VERSION 3 KEEP VERSION", CHANGE)
    assert p.sql("SELECT * FROM t ORDER BY id") == now
    fails(-1, p.sql, "RESTORE TABLE t TO VERSION 1 KEEP VERSION SCOPE q", CHANGE)
    refused(p.sql, "RESTORE TABLE t TO VERSION 1 KEEP", CHANGE)
    p.sql("RESTORE TABLE t TO VERSION 1", CHANGE)
    assert [x[0] for x in p.sql("SHOW VERSIONS FROM t")] == [1, 2, 3, 4]
    # a change that kept nothing lies between: refused, and nothing is different
    p.sql("UPDATE t SET a = 'q' WHERE id = 3", CHANGE)
    now = p.sql("SELECT * FROM t ORDER BY id")
    refused(p.sql, "RESTORE TABLE t TO VERSION 1 KEEP VERSION", CHANGE)
    assert p.sql("SELECT * FROM t ORDER BY id") == now
    # imports and backups say what they are
    k = zag(one(one(p.ask(20, (1, p.file), (2, "a.csv"), (3, 7))[-1], 10), 1))
    p.ask(21, (1, p.file), (2, k), (3, b"id\n9\n8\n"[:7]))
    p.ask(22, (1, p.file), (2, "import"), (3, k), (4, json.dumps(dict(format="csv", database="main", table="t", columns=[{"from": "id", "to": "id"}]))))
    e = story(p, without_cleanup=True)["entries"][0]
    assert e["how"] == "import" and "import" in e["ops"] and "append" in e["ops"], e
    p.ask(22, (1, p.file), (2, "backup"), (5, 0), (6, "copy.vcol"))
    e = story(p, kind="backup")["entries"]
    assert len(e) == 1 and e[0]["how"] == "backup", e
    x = story(p, 1)
    assert x["backup"] and not x["changed_since_backup"], x
    p.sql("INSERT INTO t VALUES (10, 'n')", CHANGE)
    assert story(p, 1)["changed_since_backup"]
    # in a transaction it is not switched; off keeps the entries
    p.sql("BEGIN; INSERT INTO t VALUES (11, 'n')", CHANGE)
    refused(story, p, 3)
    p.sql("COMMIT", CHANGE)
    n = story(p, 1)["held"]
    x = story(p, 3)
    assert not x["on"] and x["exists"] and x["held"] >= n, x
    p.sql("INSERT INTO t VALUES (12, 'n')", CHANGE)
    assert story(p, 1)["held"] == x["held"]
    assert story(p, 2)["on"] and "unknown" in story(p)["entries"][0]["ops"]
    # with rights: only who may read all of it
    p.sql("CREATE USER boss PASSWORD 'long enough 1'; GRANT ALL, GRANT ON * TO boss; CREATE USER ann PASSWORD 'long enough 2'; GRANT SELECT ON t TO ann", CHANGE)
    r = subprocess.run([VCOL, "sql", os.path.join(d, "h.vcol"), "SET RIGHTS passwords"], capture_output=True, text=True)
    assert not r.returncode, r.stderr
    p.close()
    for user, word, may in (("ann", "long enough 2", False), ("boss", "long enough 1", True)):
        q = Page(s, secret=p.secret)
        q.open("h.vcol")
        for change in (0, 1) if user else ():
            q.ask(DO, (1, q.file), (2, 29), (3, user), (4, word), (5, change))
        if may:
            q.sql("INSERT INTO t VALUES (20, 'n')", CHANGE)
            e = story(q)["entries"]
            assert next(x for x in e if x["how"] == "SQL INSERT")["who"] == "boss", e[:4]
            assert story(q, 3)["on"] is False
            q.close()
            q = Page(s, secret=p.secret)     # nobody is signed in: the account the file belongs to
            q.open("h.vcol")
            assert story(q, 1)["on"] is False
        else:
            for do in (1, 2, 3, 4):
                fails(-4, story, q, do)
        q.close()
    s.end()


def e_code(p, sql):                      # what the engine itself says of it
    if sql is None:
        return -1
    try:
        p.sql(sql, CHANGE)
    except Fail as e:
        return e.code
    raise AssertionError("it went through")



def signin(d):
    """with a file of users nothing goes without signing in, and then only what the user may"""
    data, files = os.path.join(d, "data"), os.path.join(d, "files")
    os.mkdir(data)
    os.mkdir(files)

    def put(name, text):
        with open(os.path.join(d, name), "w") as f:
            f.write(text + "\n")
        return os.path.join(d, name)
    master = put("master", "the password of the file")
    env = dict(os.environ, VCOL_DATA_DIR=data, VCOL_CONFIG_DIR=data)

    def users(*a):
        subprocess.run([VCOL, "users", *a, "--master-file", master], env=env, check=True, capture_output=True)
    users("init")
    for name, may, more in (("boss", "all", ()), ("ann", "select", ()), ("writer", "select, insert", ()), ("none", "", ()), ("new", "select", ("--must-change",))):
        users("add", name, "--password-file", put(name, name + " password"), "--permissions", may, *more)
    r = subprocess.run([VCOL, "app", files, "--master-file", put("wrong", "not the password at all")], env=env, capture_output=True, text=True, timeout=60)
    assert r.returncode == 7 and "http" not in r.stdout, r            # without the key there is no service
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    LOGIN, PASSWORD, LOGOUT = 12, 13, 14

    def login(q, name, pw=None):
        w = one(q.ask(LOGIN, (1, name), (2, pw or name + " password"))[0], 12)
        return one(w, 2).decode(), one(w, 3, b"").decode(), one(w, 4, 0)
    fails(-4, p.ask, LIST)
    fails(-4, p.open, "s.vcol")
    a = fails(-4, login, p, "boss", "wrong password")
    assert a == fails(-4, login, p, "nobody")
    assert login(p, "BOSS", "boss password")[0] == "boss"
    fails(-4, login, Page(s, secret=p.secret), "ann", "x" * 9)
    p.open("s.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, x TEXT); INSERT INTO t VALUES (1, 'one')", CHANGE)
    fails(-4, p.sql, "CREATE USER u PASSWORD 'long enough'", CHANGE)  # all: without grant
    # another connection has the secret and is nobody yet
    q = Page(s, secret=p.secret)
    fails(-4, q.open, "s.vcol")
    assert login(q, "ann")[1] == "select"
    q.open("s.vcol")
    assert q.sql("SELECT x FROM t") == [("one",)]
    for text in ("INSERT INTO t VALUES (2, 'two')", "UPDATE t SET x = 'no'", "DELETE FROM t", "DROP TABLE t", "ALTER TABLE t ADD COLUMN y INT", "CREATE TABLE z (a INT)", "GRANT all ON * TO public", "SET RIGHTS passwords", "BEGIN IMMEDIATE; SELECT 1"):
        for more in ((), (CHANGE,)):
            try:
                q.sql(text, *more)
            except Fail:
                continue
            assert text.startswith("BEGIN"), text
    for what, a, b in ((20, "t", None), (18, "main", None), (11, None, None)):      # DROP, DROP_DB, VACUUM
        fails(-4, q.ask, DO, (1, q.file), (2, what), *([(3, a)] if a else []), (5, 1))
    try:
        q.open("made.vcol", create=True)
        raise AssertionError("made")
    except Fail as e:
        assert e.code == -4 and not os.path.exists(os.path.join(files, "made.vcol"))
    p.sql("INSERT INTO t VALUES (3, 'three')", CHANGE)                 # the reader holds no lock
    # out: the files are closed, and the next one has the own rights
    q.ask(LOGOUT)
    fails(-4, q.sql, "SELECT 1")
    login(q, "writer")
    fails(-2, q.sql, "SELECT 1")                                       # this file belonged to ann
    q.open("s.vcol")
    q.sql("INSERT INTO t VALUES (4, 'four')", CHANGE)
    fails(-4, q.sql, "DELETE FROM t", CHANGE)
    # the history names who was signed in, not the account of the computer; only who may do everything switches it
    refused(story, q, 2)
    assert story(p, 2)["on"]
    q.sql("INSERT INTO t VALUES (5, 'five')", CHANGE)
    p.sql("INSERT INTO t VALUES (6, 'six')", CHANGE)
    assert [(e["who"], e["how"]) for e in story(p, limit=2, without_cleanup=True)["entries"]] == [("boss", "SQL INSERT"), ("writer", "SQL INSERT")], story(p)
    refused(story, q, 3)
    q.ask(LOGOUT)
    login(q, "none")
    fails(-4, q.ask, LIST)
    q.ask(LOGOUT)
    # a password that has to be changed
    assert login(q, "new")[2] == 1
    fails(-4, q.ask, LIST)
    fails(-4, q.ask, PASSWORD, (1, "wrong password"), (2, "another password"))
    w = one(q.ask(PASSWORD, (1, "new password"), (2, "another password"))[0], 12)
    assert one(w, 4, 0) == 0
    q.ask(LIST)
    q.ask(LOGOUT)
    fails(-4, login, q, "new")
    login(q, "new", "another password")
    assert p.sql("SELECT count(*) FROM t") == [(5,)]
    s.end()


USERS, USER_SET, USER_REMOVE = 17, 18, 19


def with_users(d, *people):
    """a file of users, a folder, and a service; people: name, permissions, more options"""
    data, files = os.path.join(d, "data"), os.path.join(d, "files")
    os.mkdir(data)
    os.mkdir(files)

    def put(name, text):
        with open(os.path.join(d, name), "w") as f:
            f.write(text + "\n")
        return os.path.join(d, name)
    master = put("master", "the password of the file")
    env = dict(os.environ, VCOL_DATA_DIR=data, VCOL_CONFIG_DIR=data)

    def users(*a, ok=True):
        r = subprocess.run([VCOL, "users", *a, "--master-file", master], env=env, capture_output=True, text=True, timeout=120)
        assert (r.returncode == 0) == ok, r
        return r.stdout
    users("init")
    for name, may, *more in people:
        users("add", name, "--password-file", put(name, name + " password"), "--permissions", may.replace("FILES", files), *more)
    return data, files, master, users


def login(q, name, pw=None):
    return one(q.ask(12, (1, name), (2, pw or name + " password"))[0], 12)


def nodes(d):
    """a file whose cluster has another file: who has fewer rights there does not get its keys by moving them here"""
    data, files, master, users = with_users(d, ("boss", "all, grant, users"), ("one", 'all, grant on "FILES/a.vcol"'), ("less", 'all, grant on "FILES/a.vcol"; select on "FILES/b.vcol"'), ("both", 'all, grant on "FILES/*"'))
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "boss")
    for name in ("b.vcol", "a.vcol"):
        p.open(name, create=True)
        p.sql("CREATE TABLE t (id INT)", CHANGE)
    p.sql("CLUSTER MODE files", CHANGE)
    p.sql("CLUSTER MEET '%s/b.vcol' 'second'" % files, CHANGE)
    p.sql("CLUSTER MOVESLOTS '0-16383' 'second'", CHANGE)
    b = Page(s, secret=p.secret)
    login(b, "boss")
    b.open("b.vcol")
    b.sql("KEY SET k 'the secret'", CHANGE)
    for name in ("one", "less", "both"):
        q = Page(s, secret=p.secret)
        login(q, name)
        q.open("a.vcol")
        if name == "both":
            q.sql("CLUSTER MOVESLOTS '0-16383' 'node-a'", CHANGE)
            assert "the secret" in str(q.sql("KEY GET k"))
            break
        for sql in ("CLUSTER MOVESLOTS '0-16383' 'node-a'", "CLUSTER SYNC", "CLUSTER NAME 'second' 'third'"):
            try:
                e = str(q.sql(sql, CHANGE))
            except Fail as x:
                e = str(x)
            assert "the secret" not in e and files not in e, e
        try:
            assert "the secret" not in str(q.sql("KEY GET k"))
        except Fail:
            pass
        assert "the secret" in str(b.sql("KEY GET k"))
    s.end()


def permitted(d):
    """rights on single tables, programs that do no more than who calls them, hidden names, and changes while the service runs"""
    data, files, master, users = with_users(d, ("boss", "all, grant, users"), ("one", 'select, insert on "FILES/s.vcol#main.a"; select on "FILES/other/*"'), ("runs", 'execute, select on "FILES/s.vcol#main.a"; execute on "FILES/s.vcol"'))
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    w = login(p, "boss")
    assert one(w, 5) == 1 and one(w, 6) == 30 * 60000
    p.open("s.vcol", create=True)
    p.sql("CREATE TABLE a (id INT PRIMARY KEY, x TEXT); CREATE TABLE secret_b (id INT PRIMARY KEY, hidden_col TEXT); INSERT INTO a VALUES (1, 'one'); INSERT INTO secret_b VALUES (1, 'b')", CHANGE)
    r = subprocess.run([VCOL, "sql", files + "/s.vcol", "CREATE PROCEDURE wipe() BEGIN DELETE FROM secret_b; END"], capture_output=True, text=True, timeout=60)      # never over a connection
    assert r.returncode == 0, r
    p.open("t.vcol", create=True)
    q = Page(s, secret=p.secret)
    w = login(q, "one")
    assert files not in one(w, 3).decode() and "{0}/s.vcol#main.a" in one(w, 3).decode() and not one(w, 5)
    names = q.ask(LIST)[0]
    assert b"s.vcol" in names and b"t.vcol" not in names
    assert fails(-4, q.open, "t.vcol") == fails(-4, q.open, "not_there.vcol")      # whether it is there is not told
    q.open("s.vcol")
    assert q.sql("SELECT x FROM a") == [("one",)]
    q.sql("INSERT INTO a VALUES (2, 'two')", CHANGE)
    fails(-4, q.sql, "DELETE FROM a", CHANGE)
    x, y = fails(-2, q.sql, "SELECT * FROM secret_b"), fails(-2, q.sql, "SELECT * FROM secret_c")
    assert x.replace("secret_b", "secret_c") == y and "hidden_col" not in x
    for what in range(1, 60):                                          # nothing that vdb_do knows tells the name
        try:
            o = b"".join(q.ask(DO, (1, q.file), (2, what)))
        except Fail as e:
            o = str(e).encode()
        assert b"secret_b" not in o and b"hidden_col" not in o, (what, o[:300])
    # a program with the rights of its maker, called by somebody with fewer
    r = Page(s, secret=p.secret)
    login(r, "runs")
    r.open("s.vcol")
    fails(-4, r.sql, "CALL wipe()", CHANGE)
    p.open("s.vcol")
    assert p.sql("SELECT count(*) FROM secret_b") == [(1,)]
    # from outside and from inside, while it runs
    users("set", "one", "--permissions", 'select on "%s/s.vcol"' % files)
    assert q.sql("SELECT hidden_col FROM secret_b") == [("b",)]
    fails(-4, q.sql, "INSERT INTO a VALUES (3, 'no')", CHANGE)
    fails(-4, q.ask, USERS)
    j = json.loads(one(one(p.ask(USERS)[0], 10), 2))
    assert j["folders"] == [files] and [u["name"] for u in j["users"]] == ["boss", "one", "runs"]
    no = {u["name"]: u["idx"] for u in j["users"]}
    p.ask(USER_SET, (1, no["one"]), (7, 2))
    try:
        fails(-4, q.sql, "SELECT 1")
    except SignedOut:                                                  # the service looks by itself too, every 30 seconds
        pass
    for bad in ((USER_SET, (1, no["boss"]), (7, 2)), (USER_SET, (1, no["boss"]), (5, "all")), (USER_REMOVE, (1, no["boss"]))):
        fails(-4, p.ask, *bad)
    fails(-1, p.ask, USER_SET, (1, no["runs"]), (5, "select on relative.vcol"))
    p.ask(USER_SET, (2, "late"), (4, "late password"), (5, "select"))
    login(Page(s, secret=p.secret), "late")
    p.ask(USER_REMOVE, (1, no["runs"]))
    assert '"late"' in users("list", "--json") and '"runs"' not in users("list", "--json")
    s.end()


def protected(d):
    """a database that only the service can read, made there and made of an ordinary one"""
    data, files, master, users = with_users(d, ("boss", "all, grant"), ("ann", 'select on "FILES/new.vcol#main.t"'), ("low", 'select on "FILES/plain.vcol"'))
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "boss")
    word = "a word to look for"
    hidden = []                                                              # plain.vcol is protected from here on: no word is left in Config.vcol

    def fill(q):
        q.sql("CREATE TABLE t (id INT PRIMARY KEY, x TEXT)", CHANGE)
        for k in range(40):
            q.sql("INSERT INTO t SELECT g + %d, '%s ' || g FROM generate_series(0, 99) AS s(g)" % (k * 100, word), CHANGE)
        q.sql("UPDATE t SET x = 'changed' WHERE id < 10; DELETE FROM t WHERE id >= 3990", CHANGE)
        q.sql("CREATE FUNCTION told() RETURNS text BEGIN RETURN '%s'; END" % word, CHANGE)

    def clean(name):
        for f in os.listdir(files):
            if f.startswith(name) and ".lock" not in f:
                b = open(os.path.join(files, f), "rb").read()
                assert not b or b.startswith(b"VCOLPROT"), (f, b[:16])
                assert word.encode() not in b and b"VCLF" not in b
        config = open(os.path.join(files, "Config.vcol"), "rb").read()           # its programs lie there, encrypted as beside it
        assert (name + ".qvcol").encode() in config and (word.encode() not in config or name != "plain" and os.path.exists(os.path.join(files, "plain.vcol")) and not hidden), (name, (name + ".qvcol").encode() in config, config.count(word.encode()), len(config))
    p.file = one(one(p.ask(OPEN, (2, "new.vcol"), (3, 1), (5, 1))[0], 5), 1)
    fill(p)
    clean("new")
    p.open("plain.vcol", create=True)
    fill(p)
    want = p.sql("SELECT * FROM t ORDER BY id")
    s.end()
    clean("new")
    plain = os.path.join(files, "plain.vcol")
    other = lambda f: subprocess.run([VCOL, "sql", f, "SELECT count(*) FROM t"], capture_output=True, text=True, timeout=60)
    assert "3990" in other(plain).stdout and other(os.path.join(files, "new.vcol")).returncode
    users("protect", plain)
    users("protect", plain, ok=False)
    hidden.append(1)
    clean("plain")
    assert other(plain).returncode and not [f for f in os.listdir(files) if "protect" in f]
    r = subprocess.run([VCOL, "pkg", plain], capture_output=True, text=True, timeout=60)      # not without the users file, and nothing half is left
    assert r.returncode and not [f for f in os.listdir(files) if "pkg" in f], (r, os.listdir(files))
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "boss")
    for name in "new.vcol", "plain.vcol":
        p.open(name)
        assert p.sql("SELECT * FROM t ORDER BY id") == want, name
        p.sql("INSERT INTO t VALUES (9999, 'late')", CHANGE)
        clean(name[:-5])
    s.end()
    # searching: a protected database too, for who has signed in, table by table; and no word of it is left on the disk
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "boss")
    p.open("new.vcol")
    p.sql("CREATE TABLE other (x TEXT)", CHANGE)
    p.sql("INSERT INTO other VALUES ('a word to look for, of the boss')", CHANGE)
    look = lambda q, of=4, name="new.vcol", **o: json.loads(one(one(q.ask(38, (1, of), (2, 0), (3, name), (4, json.dumps({"do": "count", "pattern": word, **o})))[-1], 10, b""), 2))
    found = lambda r: {x.get("table"): x["hits"] for x in r["in"]}
    assert found(look(p)) == {"t": 3980, "other": 1}, look(p)
    ann, low = Page(s, secret=p.secret), Page(s, secret=p.secret)
    login(ann, "ann")
    login(low, "low")
    a = look(ann)
    assert found(a) == {"t": 3980} and "other" not in json.dumps(a), a
    for o in ({"tables": "other"}, {"tables": ["t", "other"]}, {"user": 1, "tables": "other"}):
        try:
            r = look(ann, **o)
            assert "other" not in found(r), r
        except Fail:
            pass
    fails(-4, lambda: look(ann, of=1))                                       # its bytes are more than its table
    fails(-4, lambda: look(low))
    assert found(look(low, name="plain.vcol")) == {"t": 3980}
    s.end()
    clean("new")
    clean("plain")
    for at, _, names in os.walk(d):                                          # caches, states, logs
        for n in names:
            if not n.startswith("approved-"):                                # the programs that this account approved, whose text it has seen
                assert word.encode() not in open(os.path.join(at, n), "rb").read(), (at, n)
    users("unprotect", plain)
    assert "3991" in other(plain).stdout
    assert open(plain, "rb").read(8) != b"VCOLPROT"


def idle(d):
    """who does nothing is signed out; what the page asks by itself does not count"""
    data, files, master, users = with_users(d, ("ann", "all", "--policies", '{"idle_minutes":1}'))
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "ann")
    p.open("s.vcol", create=True)
    t = time.monotonic()
    try:
        while time.monotonic() - t < 150:
            p.no += 1
            p.got[p.no] = []
            p.s.sendall(p.frame(2, msg((1, p.no), (QUERY, msg((1, p.file), (2, "SELECT 1"))), (30, 1))))
            p.wait(p.no)
            time.sleep(1)
        raise AssertionError("still signed in")
    except SignedOut:
        assert 55 < time.monotonic() - t < 100
    s.end()


def oauth(d):
    """a provider signs somebody in: only with its own proof, for this program and this attempt"""
    import http.server
    import ssl
    import threading
    import urllib.parse
    key, pem = os.path.join(d, "k.pem"), os.path.join(d, "c.pem")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", pem, "-days", "2", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"], check=True, capture_output=True)
    b64 = lambda b: base64.urlsafe_b64encode(b).rstrip(b"=").decode()
    change, asked = {}, {}

    class Provider(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def say(self, o):
            b = json.dumps(o).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_GET(self):
            self.say({"issuer": change.get("issuer", issuer), "authorization_endpoint": issuer + "/in", "token_endpoint": issuer + "/token"})

        def do_POST(self):
            q = dict(urllib.parse.parse_qsl(self.rfile.read(int(self.headers["Content-Length"])).decode()))
            good = q["code"] == "the code" and q["client_secret"] == "s3cret/+" and b64(hashlib.sha256(q["code_verifier"].encode()).digest()) == asked["code_challenge"]
            now = int(time.time())
            t = dict({"iss": issuer, "aud": "vcol", "sub": "4711", "nonce": asked["nonce"], "iat": now, "exp": now + 60}, **change)
            self.say({"id_token": ".".join((b64(b"{}"), b64(json.dumps(t).encode()), "x"))} if good else {"error": "invalid_grant"})
    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Provider)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(pem, key)
    web.socket = tls.wrap_socket(web.socket, server_side=True)
    issuer = "https://localhost:%d" % web.server_port
    threading.Thread(target=web.serve_forever, daemon=True).start()
    data, files, master, users = with_users(d, ("ann", "select"))
    with open(os.path.join(d, "secret"), "w") as f:
        f.write("s3cret/+\n")
    users("provider", "Test", "--oauth-issuer", issuer, "--client-id", "vcol", "--client-secret-file", os.path.join(d, "secret"))
    assert "s3cret" not in users("provider")

    def begin(p, link=0):
        u = one(one(p.ask(15, (1, "Test"), (2, link))[0], 14), 1).decode()
        assert u.startswith(issuer + "/in?")
        asked.clear()
        asked.update(urllib.parse.parse_qsl(u.split("?", 1)[1]))
        return asked["state"]

    def back(s, state, code="the code", more=""):
        return s.get("/oauth?" + urllib.parse.urlencode({"code": code, "state": state}) + more)

    def finish(p):
        return one(p.ask(16)[0], 12)
    s = Service(files, more=("--master-file", master), data=data)       # this certificate is not trusted
    p = Page(s)
    fails(-5, begin, p)
    s.end()
    s = Service(files, more=("--master-file", master), data=data, env={"SSL_CERT_FILE": pem})
    p = Page(s)
    state = begin(p)
    assert finish(p) is None
    assert b" 404 " in back(s, "0" * 64) and b" 200 " in back(s, state) and b" 404 " in back(s, state)
    fails(-4, finish, p)                                               # nobody has this account yet
    fails(-4, begin, p, 1)
    login(p, "ann")
    back(s, begin(p, 1))
    assert one(finish(p), 2) == b"ann"
    p.ask(14)
    for bad in ({"sub": "4712"}, {"aud": "other"}, {"aud": ["vcol", "other"]}, {"iss": "https://localhost"}, {"nonce": "x"}, {"exp": 1}):
        change.update(bad)
        back(s, begin(p))
        fails(-4, finish, p)
        change.clear()
    back(s, begin(p), "another code")
    fails(-4, finish, p)
    back(s, begin(p), more="&iss=https%3A%2F%2Fevil.example")
    fails(-4, finish, p)
    back(s, begin(p))
    assert one(finish(p), 2) == b"ann"
    p.ask(LIST)
    s.end()
    web.shutdown()


def workers(d):
    """long work of people who sign in: whose it is, where it may write, what of it is encrypted, and that it ends with the rights"""
    data, files, master, users = with_users(d, ("boss", "all, grant, users"), ("reads", 'select on "FILES/s.vcol"; select, create on "FILES/out/*"'), ("writes", 'select, insert, create on "FILES/s.vcol"'))
    os.mkdir(files + "/out")
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "boss")
    p.file = one(one(p.ask(OPEN, (2, "s.vcol"), (3, 1), (5, 1))[0], 5), 1)      # protected
    p.sql("CREATE TABLE a (id INT PRIMARY KEY, x TEXT); INSERT INTO a VALUES (1, 'one'), (2, 'two')", CHANGE)
    w = Work(p)
    cols = same("id", "x")
    rows = lambda n, at=0: ("id,x\n" + "".join("%d,word %d\n" % (k + at, k) for k in range(n))).encode()
    assert w.done(p.wait(w.begin("import", w.send("a.csv", rows(5, 10)), database="main", table="a", columns=cols)))[1]["rows"] == 5      # into a file that is encrypted
    k = w.send("d.sql", b"CREATE TABLE z (id INT PRIMARY KEY); INSERT INTO z VALUES (7);")
    p.wait(w.begin("look", k, format="postgres"))
    p.wait(w.begin("import", k, format="postgres", database="old"))
    assert p.sql("SELECT id FROM old.z") == [(7,)] and p.sql("SELECT count(*) FROM a") == [(7,)]
    # copies of an encrypted file are encrypted, and can be read here; tables for other programs are not
    p.wait(w.begin("backup", path="copy.vcol"))
    p.wait(w.begin("export", path="part.vcol", format="vcol", database="main", table="a"))
    p.wait(w.begin("export", path="a.csv", format="csv", database="main", table="a"))
    for name in ("s.vcol", "copy.vcol", "part.vcol"):
        assert open(os.path.join(files, name), "rb").read(8) == b"VCOLPROT", name
    assert open(files + "/a.csv").read().startswith("id,x\n1,one\n")
    c = Page(s, secret=p.secret)
    login(c, "boss")
    c.open("copy.vcol")
    assert c.sql("SELECT count(*) FROM a") == [(7,)] and c.sql("SELECT id FROM old.z") == [(7,)]
    c.open("part.vcol")
    # who only reads
    q = Page(s, secret=p.secret)
    login(q, "reads")
    q.open("s.vcol")
    v = Work(q)
    fails(-4, v.send, "b.csv", rows(3, 50))
    fails(-4, lambda: q.wait(v.begin("export", path="b.csv", format="csv", database="main", table="a")))
    fails(-4, lambda: q.wait(v.begin("backup", path="b.vcol")))
    fails(-4, lambda: q.wait(v.begin("vacuum")))
    assert not os.path.exists(files + "/b.csv")
    q.wait(v.begin("export", path="out/b.csv", format="csv", database="main", table="a", where="id < 3"))
    assert len(open(files + "/out/b.csv").read().splitlines()) == 3
    fails(-4, lambda: q.wait(v.begin("export", path="out/b.csv", format="csv", database="main", table="a", replace=True)))      # there is something, and nothing says that it may go
    # servers belong to who has all power
    for ask in ((25,), (26, (1, 7), (3, "mine")), (LIST, (1, 1001)), (OPEN, (1, 1001), (2, "x.vcol"))):
        fails(-4, q.ask, *ask)
    assert p.ask(25)
    # the work of one is not told to another; it is there again after signing out and in
    r = Page(s, secret=p.secret)
    login(r, "writes")
    r.open("s.vcol")
    x = Work(r)
    n = 1500000
    fails(-4, lambda: r.wait(x.begin("import", x.send("d.sql", b"CREATE TABLE y (id INT);"), format="postgres", database="more")))
    big = x.send("big.csv", rows(n, 100))
    x.begin("import", big, database="main", table="a", columns=cols, note={"id": "mine", "name": "Import"})
    x.begin("import", big, database="main", table="b", new=True, columns=cols, note={"id": "next", "name": "Import"})
    assert [y[1]["id"] for y in x.list()] == ["mine", "next"] and w.list() == [] and v.list() == []
    no = x.list()[0][0]
    fails(-2, p.ask, 24, (1, no))
    r.ask(14)
    fails(-4, r.ask, 23)
    login(r, "writes")
    assert [y[1]["id"] for y in x.list()] == ["mine", "next"]
    assert x.done(r.wait(r.send(24, (1, no))))[1]["rows"] == n
    # other rights: what goes on ends, with its page and without
    r.open("s.vcol")
    at = p.sql("SELECT count(*) FROM a")
    again = x.begin("import", x.send("big.csv", rows(n, 5000000)), database="main", table="a", columns=cols, note={"id": "third", "name": "Import"})
    who = {u["name"]: u["idx"] for u in json.loads(one(one(p.ask(USERS)[0], 10), 2))["users"]}["writes"]
    p.ask(USER_SET, (1, who), (5, 'select on "%s/s.vcol"' % files))
    r.ask(LIST)
    assert "stopped" in str(refused(r.wait, again))
    assert p.sql("SELECT count(*) FROM a") == at
    p.ask(USER_SET, (1, who), (7, 2))
    assert b"writes" in b"".join(p.ask(USERS))
    s.end()
    assert not [y for y in os.listdir(files) if ".take-" in y], os.listdir(files)


def left(d):
    """long work goes on when its page has gone, but not when its user may not go on: the service looks every 30 seconds"""
    data, files, master, users = with_users(d, ("boss", "all, grant, users"), ("ann", 'select on "FILES/s.vcol"; create, drop on "FILES/out/*"'))
    os.mkdir(files + "/out")
    s = Service(files, more=("--master-file", master), data=data)
    p = Page(s)
    login(p, "boss")
    p.open("s.vcol", create=True)
    w = Work(p)
    n = 300000
    w.do("import", w.send("a.csv", ("id\n" + "".join("%d\n" % k for k in range(n))).encode()), database="main", table="a", new=True, columns=same("id"))
    q = Page(s, secret=p.secret)
    login(q, "ann")
    q.open("s.vcol")
    v = Work(q)
    v.begin("export", path="out/x.csv", format="csv", database="main", sql="SELECT count(*) FROM a x, a y WHERE x.id + y.id = -5", note={"id": "long", "name": "Export"})
    time.sleep(1)
    q.close()
    who = {u["name"]: u["idx"] for u in json.loads(one(one(p.ask(USERS)[0], 10), 2))["users"]}["ann"]
    q = Page(s, secret=p.secret)
    login(q, "ann")
    v = Work(q)
    print("        while it goes on:", v.list())
    assert [(y[1]["id"], y[3]) for y in v.list()] == [("long", 1)], v.list()      # it goes on
    q.close()
    p.ask(USER_SET, (1, who), (7, 2))
    time.sleep(34)                       # nobody asks for it: the service finds out by itself
    p.ask(USER_SET, (1, who), (7, 1))
    q = Page(s, secret=p.secret)
    login(q, "ann")
    v = Work(q)
    assert [(y[1]["id"], y[3]) for y in v.list()] != [("long", 1)], "it still runs"
    e = str(refused(q.ask, 24, (1, v.list()[0][0])))
    assert "stopped" in e, e
    assert os.listdir(files + "/out") == []
    s.end()


def build(d):
    """code in a file system, with the compilers of this computer: off until they are switched on and the folder is trusted, and with users only for those who were named on this computer"""
    if not shutil.which("gcc"):
        return print("  no gcc: left out")
    EXTERN, BUILD = 35, 13
    data, files = os.path.join(d, "data"), os.path.join(d, "files")
    for x in (data, files):
        os.mkdir(x)
    env = {k: os.path.join(d, k) for k in ("VCOL_CACHE_DIR", "VCOL_STATE_DIR")}
    full = {**os.environ, **env, "VCOL_DATA_DIR": data, "VCOL_CONFIG_DIR": data}

    def run(*a, ok=0, give=None):
        r = subprocess.run([VCOL, *a], env=full, capture_output=True, text=True, input=give)
        assert ok is None or r.returncode == ok, (a, r)
        return r.stdout + r.stderr

    def code(p, what, folder="/code", at="c.vcol", **k):
        m = one(p.ask(EXTERN, (2, BUILD), *([(4, at)] if at else []), (7, json.dumps({"do": what, **({"folder": folder} if folder else {}), **k})))[-1], 10, b"")
        t = one(m, 2, b"null") or b"null"
        assert d not in t.decode() and "/home/" not in t.decode(), t
        return json.loads(t)
    f, src = os.path.join(files, "c.vcol"), os.path.join(d, "a.c")
    with open(src, "w") as o:
        o.write('#include <stdio.h>\nint main(int c, char **v) { char b[9] = ""; if (fgets(b, 9, stdin)) {} printf("hi %s %s\\n", c > 1 ? v[1] : "-", b); return c > 2; }\n')
    run("fs", f, "make")
    run("fs", f, "mkdir", "/code")
    run("fs", f, "put", src, "/code/a.c")

    # the command line
    assert "gcc" in run("dev") and "is not trusted" in run("dev", f, "run", "/code", "--file", "a.c", ok=None)
    run("dev", f, "trust", "/code", ok=1)
    a = run("dev", f, "languages", "/code")
    assert "format: 1" in a and "  c: {" in a, a
    s = Service(files, data=data, env=env)
    p = Page(s)
    fails(-4, lambda: code(p, "build", file="a.c"))
    fails(-4, lambda: p.ask(EXTERN, (2, BUILD), (7, json.dumps({"do": "on", "name": "gcc", "path": "/bin/sh"}))))
    assert [x for x in code(p, "on", folder=None, at=None, name="gcc") if x["name"] == "gcc"][0]["on"] is True
    state = code(p, "trust")["state"]
    for k in ({"less": True}, {"far": False}, {"user": "x"}):
        fails(-4, lambda: code(p, "trust", state=state, **k))
    for what in ("allow", "builders", "forbid"):
        fails(-4, lambda: code(p, what, folder=None, at=None))
    code(p, "trust", state=state)
    a = code(p, "run", file="a.c", args=["you"], input="in")
    assert a["ok"] and a["steps"][-1]["text"] == "hi you in\n" and a["locks"] == ["files", "network"], a
    code(p, "keep", path="vcol-build/a", to="a.out")
    for q in ('[]', '{', '{"do":"none"}', '{"do":"build"}'):
        fails(-1, lambda: p.ask(EXTERN, (2, BUILD), (4, "c.vcol"), (7, q)))
    s.end()
    assert "hi all" in run("dev", f, "run", "/code", "--file", "a.c", "--", "all") and "hi - typed" in run("dev", f, "run", "/code", "--file", "a.c", "--input", "-", give="typed")
    run("dev", f, "run", "/code", "--file", "a.c", "--", "1", "2", ok=1)
    assert json.loads(run("dev", f, "check", "/code", "--file", "a.c", "--json", "--quiet"))["ok"] is True
    run("dev", f, "keep", "/code", "vcol-build/a", "b.out")
    assert "a.out" in run("fs", f, "ls", "/code") and "b.out" in run("fs", f, "ls", "/code")

    # with users: ann and low were named here, ben was not, eve is not known in the file system; low may only read the file; boss has every right, and was not named either
    def put(name, text):
        with open(os.path.join(d, name), "w") as o:
            o.write(text + "\n")
        return os.path.join(d, name)
    master, no_ = put("master", "the password of the file"), {}
    run("users", "init", "--master-file", master)
    for name, may in (("boss", "all, users"), ("ann", "select, insert, update, delete"), ("ben", "select, insert, update, delete"), ("eve", "select, insert, update, delete"), ("low", "select")):
        run("users", "add", name, "--password-file", put(name, name + " password"), "--permissions", may, "--master-file", master)
    for x in [json.loads(x) for x in run("users", "list", "--json", "--master-file", master).splitlines() if x[:1] == "{"]:
        no_[x["name"]] = str(x.get("idx", x.get("number", x.get("id"))))
    for name in ("ann", "ben", "low"):
        run("fs", f, "user-add", name, "--signin", no_[name])
        run("fs", f, "rule", "/code", name, "grant", "all")
    run("dev", "allow", "ann", ok=1)                                   # without --yes in a script: nothing is done
    assert "ann" not in run("dev", "builders")
    for name in ("ann", "low", "eve"):
        run("dev", "allow", name, "--yes")
    s = Service(files, more=("--master-file", master), data=data, env=env)
    first = Page(s)
    fails(-4, lambda: code(first, "run", file="a.c"))
    first.ask(12, (1, "ann"), (2, "ann password"))

    def as_(name):
        q = Page(s, secret=first.secret)
        q.ask(12, (1, name), (2, name + " password"))
        return q
    ann, ben, eve, low, boss = first, as_("ben"), as_("eve"), as_("low"), as_("boss")
    run("dev", f, "trust", "/code", "--yes")
    a = code(ann, "run", file="a.c", args=["ann"])
    assert a["ok"] and a["steps"][-1]["text"].startswith("hi ann") and a["locks"] == ["files", "network"], a
    code(ann, "keep", path="vcol-build/a", to="by.ann")
    assert code(low, "languages")["languages"][0]["name"] == "c"
    for q in (ben, eve, boss, low):                                     # low: the file system would let them, the rights on the file do not
        fails(-4, lambda: code(q, "run", file="a.c"))
    for what in ("trust", "distrust", "lock", "clean", "install"):
        fails(-4, lambda: code(ann, what))
    fails(-4, lambda: ann.ask(EXTERN, (2, BUILD), (4, "c.vcol"), (7, json.dumps({"do": "run", "folder": "/code", "file": "a.c", "user": "boss"}))))
    for q, what in ((ann, "tools"), (ann, "off"), (boss, "off"), (boss, "on")):
        fails(-4, lambda: code(q, what, folder=None, at=None, **({} if what == "tools" else {"name": "gcc"})))
    assert len(code(boss, "tools", folder=None, at=None)) > 7
    run("fs", f, "put", src, "/code/Makefile")                       # what decides has changed: nobody builds until it was looked at
    fails(-4, lambda: code(ann, "run", file="a.c"))
    run("dev", f, "trust", "/code", "--yes")
    assert code(ann, "run", file="a.c")["ok"]
    run("dev", "off", "all")
    fails(-14, lambda: code(ann, "run", file="a.c"))
    run("dev", "forbid", "ann")
    fails(-4, lambda: code(ann, "run", file="a.c"))
    s.end()


def code(d):
    """code in a file system, with the git of this computer: off until it is switched on, and with users only what each of them may"""
    if not shutil.which("git"):
        return print("  no git: left out")
    EXTERN, GIT, G = 35, 12, 3
    data, files = os.path.join(d, "data"), os.path.join(d, "files")
    for x in (data, files):
        os.mkdir(x)
    env = {k: os.path.join(d, k) for k in ("VCOL_CACHE_DIR", "VCOL_STATE_DIR")}
    full = {**os.environ, **env, "VCOL_DATA_DIR": data, "VCOL_CONFIG_DIR": data}

    def run(*a, ok=True):
        r = subprocess.run([VCOL, *a], env=full, capture_output=True, text=True)
        assert not ok or r.returncode == 0, (a, r)
        return r.stdout + r.stderr

    def git(p, what, folder="/code", to=None, path="c.vcol", **k):
        m = one(p.ask(EXTERN, (1, G), (2, GIT), (4, path), *([(6, to)] if to else []), (7, json.dumps({"do": what, "folder": folder, **k})))[-1], 10, b"")
        return json.loads(one(m, 2, b"null") or b"null")
    f, by = os.path.join(files, "c.vcol"), {"name": "Page", "mail": "p@example.org"}
    run("fs", f, "make")
    run("fs", f, "mkdir", "/code")
    s = Service(files, data=data, env=env)
    p = Page(s)
    assert [x["name"] for x in json.loads(one(one(p.ask(EXTERN, (2, 1))[-1], 10), 2))] == ["LibreOffice", "FFmpeg", "Git"]
    no = fails(-14, lambda: git(p, "make", by=by))
    assert "/" + "home" not in no and d not in no, no
    a = one(one(p.ask(EXTERN, (1, G), (2, 2))[-1], 10), 2).decode()
    assert json.loads(a)["on"] is True and "/git" not in a.replace("//git-scm.com", ""), a
    git(p, "make", by=by)
    c = git(p, "write", text="one", by=by, changes=[{"path": "a.txt", "text": "hello\n"}])["commit"]
    assert git(p, "log")[0]["id"] == c and git(p, "log")[0]["name"] == "Page" and git(p, "files")[0]["name"] == "a.txt"
    assert git(p, "give", to="all.bundle")["bytes"] == os.path.getsize(os.path.join(files, "all.bundle"))
    fails(-3, lambda: git(p, "give", to="all.bundle"))
    git(p, "give", to="all.bundle", replace=True)
    subprocess.run(["git", "clone", "-q", os.path.join(files, "all.bundle"), os.path.join(d, "clone")], check=True, capture_output=True)
    assert open(os.path.join(d, "clone", "a.txt")).read() == "hello\n"
    git(p, "take", folder="/two", to="all.bundle", by=by)
    assert git(p, "files", folder="/two")[0]["name"] == "a.txt"
    fails(-4, lambda: p.ask(EXTERN, (1, G), (2, GIT), (4, "c.vcol"), (7, json.dumps({"do": "give", "folder": "/code", "to": os.path.join(d, "out")}))))
    fails(-4, lambda: p.ask(EXTERN, (1, G), (2, GIT), (4, "c.vcol"), (7, json.dumps({"do": "take", "folder": "/n", "from": os.path.join(d, "clone"), "by": by}))))
    for q in ('{"do":"on"}', '{"do":"info","do":"off","folder":"/code"}', '[]', '{', '{"do":"info log","folder":"/code"}'):
        fails(-1, lambda: p.ask(EXTERN, (1, G), (2, GIT), (4, "c.vcol"), (7, q)))
    fails(-1, lambda: git(p, "info", path="../c.vcol"))
    s.end()

    # with users: ann is known in the file system and may read and write /code, ben is known and may not, eve is not known, boss has every right
    def put(name, text):
        with open(os.path.join(d, name), "w") as o:
            o.write(text + "\n")
        return os.path.join(d, name)
    master, no_ = put("master", "the password of the file"), {}
    run("users", "init", "--master-file", master)
    for name, may in (("boss", "all, users"), ("ann", "select, insert, update, delete"), ("ben", "select, insert, update, delete"), ("eve", "select, insert, update, delete"), ("low", "select")):
        run("users", "add", name, "--password-file", put(name, name + " password"), "--permissions", may, "--master-file", master)
    for x in [json.loads(x) for x in run("users", "list", "--json", "--master-file", master).splitlines() if x[:1] == "{"]:
        no_[x["name"]] = str(x.get("idx", x.get("number", x.get("id"))))
    for name in ("ann", "ben", "low"):
        run("fs", f, "user-add", name, "--signin", no_[name])
    run("fs", f, "rule", "/code", "ann", "grant", "all")
    run("fs", f, "rule", "/code", "low", "grant", "all")
    run("fs", f, "mkdir", "/own")
    run("fs", f, "put", put("x.txt", "only for ann"), "/own/x.txt")
    run("fs", f, "chown", "ann", "/own/x.txt")
    run("fs", f, "chown", "ann", "/own")
    run("fs", f, "chmod", "0700", "/own")
    s = Service(files, more=("--master-file", master), data=data, env=env)

    first = Page(s)
    fails(-4, lambda: git(first, "log"))
    first.ask(12, (1, "ann"), (2, "ann password"))

    def as_(name):
        q = Page(s, secret=first.secret)
        q.ask(12, (1, name), (2, name + " password"))
        return q
    ann, ben, eve, low, boss = first, as_("ben"), as_("eve"), as_("low"), as_("boss")
    git(ann, "write", text="from ann", by={"name": "boss", "mail": "x@example.org"}, changes=[{"path": "a.txt", "text": "ann\n"}])
    assert (git(ann, "log")[0]["name"], git(ann, "log")[0]["title"]) == ("ann", "from ann")
    fails(-4, lambda: git(ben, "write", text="x", by=by, changes=[{"path": "a.txt", "text": "ben\n"}]))
    fails(-4, lambda: git(eve, "log"))
    assert git(low, "log")[0]["title"] == "from ann"
    fails(-4, lambda: git(low, "write", text="x", by=by, changes=[{"path": "a.txt", "text": "low\n"}]))      # the file system would let them, the rights on the file do not
    fails(-4, lambda: git(low, "give", to="stolen.bundle"))
    assert git(boss, "log")[0]["title"] == "from ann"
    # searching sees what the one who has signed in may read; who that is, is not the page's to say
    look = lambda q, **o: [h["path"] for h in json.loads(one(one(q.ask(38, (1, 3), (2, 0), (3, "c.vcol"), (4, json.dumps({"do": "find", "pattern": "only for ann", **o})))[-1], 10, b""), 2))["hits"]]
    for name, q, sees in (("ann", ann, True), ("boss", boss, False), ("ben", ben, False), ("low", low, False)):
        for o in ({}, {"user": 1}, {"user": 0}, {"user": 2}, {"user": 3}):
            assert look(q, **o) == (["/own/x.txt"] if sees else []), (name, o, look(q, **o))
    for o in ({}, {"user": 1}):
        fails(-4, lambda: look(eve, **o))
    fails(-4, lambda: ann.ask(EXTERN, (1, G), (2, 3)))                 # only who manages the users switches it
    boss.ask(EXTERN, (1, G), (2, 3))
    fails(-14, lambda: git(ann, "log"))
    s.end()


def last(d):                             # what was open the last time: kept for the same folders, closed to others, never too much and never broken text
    files, other, state = os.path.join(d, "files"), os.path.join(d, "other"), os.path.join(d, "state")
    for x in files, other, state:
        os.mkdir(x)
    env = {"VCOL_STATE_DIR": state}

    kept = '{"files":[{"folder":0,"path":"\u00fc.vcol","tabs":[]}]}'
    s = Service(files, env=env)
    p = Page(s)
    first = p.ask(39)
    p.ask(39, (1, kept))
    second = p.ask(39)
    assert kept.encode() not in b"".join(first) and kept.encode() in b"".join(second), (first, second)
    for bad in b"\xff\xfe", "x" * 40000:
        try:
            p.ask(39, (1, bad))
            raise AssertionError("taken: %r" % bad[:10])
        except Fail:
            pass
    assert kept.encode() in b"".join(p.ask(39))
    s.end()
    s = Service(other, env=env)
    assert kept.encode() not in b"".join(Page(s).ask(39))
    s.end()
    s = Service(files, env=env)
    assert kept.encode() in b"".join(Page(s).ask(39))
    s.end()
    names = os.listdir(os.path.join(state, "app-last"))
    assert len(names) == 1 and names[0].endswith(".json"), names
    if not WIN:
        assert os.stat(os.path.join(state, "app-last", names[0])).st_mode & 0o777 == 0o600


TESTS = {f.__name__: f for f in (values, frozen, autosave, pages, rights, signin, code, build, nodes, permitted, protected, idle, oauth, broken, together, texts, ends, works, limits, types, keys, folder, pieces, stay, workers, left, history, views, search, last)}
if __name__ == "__main__":
    bad = 0
    for name in sys.argv[2:] or TESTS:
        with tempfile.TemporaryDirectory(prefix="vcol_app_", ignore_cleanup_errors=WIN) as d:
            t = time.monotonic()
            d = os.path.realpath(d)
            try:
                {**TESTS, "times": times}[name](d)
                print("  PASS  %s (%.1f s)" % (name, time.monotonic() - t), flush=True)
            except Exception:
                import traceback
                traceback.print_exc()
                print("  FAIL  %s" % name, flush=True)
                bad += 1
                for p in begun:
                    if p.poll() is None:
                        stop(p, KILL)
    if not sys.argv[2:]:                 # servers, and what the pages of the uses ask: files of their own
        for more in "app_net.py", "app_use.py":
            bad += subprocess.run([sys.executable, os.path.join(HERE, more), VCOL]).returncode
    sys.exit(bad != 0)
