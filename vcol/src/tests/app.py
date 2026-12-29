"""The service of the database app: app.py PROGRAM [NAME ...]. A page that is written here in Python asks it, also as nobody should. With protoc at hand every answer is also read by it."""
import base64, gzip, hashlib, json, os, re, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time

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


class Fail(Exception):
    def __init__(self, code, text, rows=None):
        super().__init__("%d %s" % (code, text))
        self.code = code
        self.rows = json.loads(rows) if rows else None


class Service:
    def __init__(self, *folders, idle=30):
        self.p = subprocess.Popen([VCOL, "app", *folders, "--idle", str(idle)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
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
        self.p.send_signal(signal.SIGINT)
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
        return json.loads(one(one(x[-1], 10), 2).decode())

    def text(**ask):
        return do(40, ask)

    def step(**ask):
        return do(37, ask)

    def states():
        return "".join(c["state"][0] for c in text(do="get")["commands"])

    def ids():
        return [int(r[0]) for r in p.sql("SELECT id FROM t ORDER BY id", CHANGE)]

    def ends(r):
        while r["state"] == "running":
            r = step(do="look", run=r["run"], seq=r["seq"], ms=5000)
        return r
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


TESTS = {f.__name__: f for f in (values, pages, rights, broken, together, texts, ends)}
if __name__ == "__main__":
    bad = 0
    for name in sys.argv[2:] or TESTS:
        with tempfile.TemporaryDirectory(prefix="vcol_app_") as d:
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
                subprocess.run(["pkill", "-INT", "-P", str(os.getpid())])
    sys.exit(bad != 0)
