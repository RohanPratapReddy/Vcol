"""vcol-docker without Docker: its commands and its service. python3 smoke_docker.py PATH/OF/vcol-docker (the program vcol beside it). As process 1 it is only tried when Linux lets
this user make a namespace (unshare)."""
import http.client
import json
import os
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time

PROGRAM = os.path.abspath(sys.argv[1])
TOKEN = "0123456789abcdef0123456789abcdef"


class Conn(http.client.HTTPConnection):
    def __init__(self, path):
        super().__init__("vcol", timeout=30)
        self.path = path

    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(30)
        self.sock.connect(self.path)


def ask(c, method, path, body=None, token=None):
    c.request(method, path, body if body is None or isinstance(body, (str, bytes)) else json.dumps(body), {"Authorization": "Bearer " + token} if token else {})
    r = c.getresponse()
    return r.status, json.loads(r.read())


def raw(path, data):
    with socket.socket(socket.AF_UNIX) as s:
        s.settimeout(30)
        s.connect(path)
        s.sendall(data)
        got = b""
        while True:
            b = s.recv(65536)
            if not b:
                return got
            got += b


def begin(sock, *options, env=None):
    p = subprocess.Popen([PROGRAM, "serve", "--socket", sock, *options], stderr=subprocess.PIPE, text=True, env=dict(os.environ, **(env or {})))
    line = p.stderr.readline()
    assert "ready" in line, line + p.stderr.read()
    return p


def end(p):
    p.send_signal(signal.SIGTERM)
    err = p.communicate(timeout=60)[1]
    assert p.returncode == 0, err


def service(d):
    sock, f = os.path.join(d, "s.sock"), os.path.join(d, "t.vcol")
    p = begin(sock)
    try:
        assert os.stat(sock).st_mode & 0o777 == 0o600
        assert subprocess.run([PROGRAM, "health", "--socket", sock]).returncode == 0
        assert subprocess.run([PROGRAM, "serve", "--socket", sock], stderr=subprocess.DEVNULL).returncode == 3      # one is there already
        c = Conn(sock)                                                 # one connection for all of these
        assert ask(c, "GET", "/health") == (200, {"ok": True})
        s, r = ask(c, "POST", "/work", {"op": "write", "path": f, "rows": [{"id": 1, "note": '"ok":false,"code":-2'}], "next": True})
        assert s == 200 and r["ok"] and r["result"]["rows"] == 1, r
        s, r = ask(c, "POST", "/work", " \n" + json.dumps({"op": "read", "path": f}, indent=1) + "\n")
        assert s == 200 and r["result"]["data"][0]["id"] == 1, r
        s, r = ask(c, "POST", "/work", {"op": "count", "path": f + ".none"})
        assert s == 404 and r["name"] == "not found", r
        for bad in "{}", "{ }", "[]", "", "{", '{"op":"count"}}', '{"op":"nothing"}', '{"op":"count","path":7}':
            s, r = ask(c, "POST", "/work", bad)
            assert s == 400 and not r["ok"], (bad, r)
        assert "threads" in ask(c, "GET", "/state")[1]
        assert ask(c, "GET", "/nothing")[0] == 404
        assert ask(Conn(sock), "GET", "/work")[0] == 405
        big = {"op": "append", "path": f, "rows": [{"id": k, "note": "x" * 100} for k in range(2, 20002)]}      # memory grows with the body
        assert ask(c, "POST", "/work", big)[1]["result"]["rows"] == 20000
        c.close()

        def one(k):
            s, r = ask(Conn(sock), "POST", "/work", {"op": "append", "path": f, "rows": [{"id": -k, "note": "t"}]})
            done.append(s == 200 and r["ok"])
        done = []
        ts = [threading.Thread(target=one, args=(k,)) for k in range(1, 33)]
        [t.start() for t in ts]
        [t.join() for t in ts]
        assert done == [True] * 32
        assert ask(Conn(sock), "POST", "/work", {"op": "count", "path": f})[1]["result"] == 20033

        two = b"GET /health HTTP/1.1\r\n\r\nGET /health HTTP/1.1\r\nConnection: close\r\n\r\n"      # at once
        assert raw(sock, two).count(b"HTTP/1.1 200") == 2
        body = json.dumps({"op": "count", "path": f}).encode()
        head = b"POST /work HTTP/1.1\r\nConnection: close\r\nContent-Length: %d\r\n" % len(body)
        assert raw(sock, head + b"Expect: 100-continue\r\n\r\n" + body).endswith(b"}")
        for wrong, status in ((b"nonsense\r\n\r\n", 400), (head + b"Content-Length: 1\r\n\r\n" + body, 400), (b"POST /work HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 400),
                              (b"POST /work HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 411), (b"POST /work HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\n", 413),
                              (b"GET /health HTTP/1.1\r\nA : b\r\n\r\n", 400), (b"GET /health HTTP/1.1\r\nA: " + b"x" * 20000 + b"\r\n\r\n", 431)):
            assert raw(sock, wrong).startswith(b"HTTP/1.1 %d " % status), (wrong[:60], status)
        idle = Conn(sock)
        idle.connect()                                                 # says nothing, and does not hold the end up
        t = time.monotonic()
        end(p)
        assert time.monotonic() - t < 6 and not os.path.exists(sock)
    finally:
        p.kill()


def port(d):
    sock, secret = os.path.join(d, "p.sock"), os.path.join(d, "token")
    with open(secret, "w") as f:
        f.write(TOKEN + "\n")
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        at = "127.0.0.1:%d" % s.getsockname()[1]
    assert subprocess.run([PROGRAM, "serve", "--socket", sock, "--listen", at], stderr=subprocess.DEVNULL).returncode == 2      # no token, no port
    p = begin(sock, "--jobs=2", env={"VCOL_LISTEN": at, "VCOL_TOKEN_FILE": secret})
    try:
        for c in http.client.HTTPConnection(at, timeout=30), Conn(sock):
            assert ask(c, "GET", "/health")[0] == 200
            assert ask(c, "GET", "/state")[0] == 401 and ask(c, "GET", "/state", token=TOKEN[:-1])[0] == 401 and ask(c, "GET", "/state", token=TOKEN + "0")[0] == 401
            assert ask(c, "GET", "/state", token=TOKEN)[0] == 200
            assert ask(c, "POST", "/work", {"op": "count", "path": "/"})[0] == 401
            c.close()
        # strangers that connect and say nothing keep nobody out, and nobody waits for them at the end
        host, number = at.split(":")
        silent = [socket.create_connection((host, int(number))) for _ in range(100)]
        for k in range(20):
            c = http.client.HTTPConnection(at, timeout=30)
            assert ask(c, "GET", "/health")[0] == 200
            c.close()
        t = time.monotonic()
        end(p)
        assert time.monotonic() - t < 6
        for x in silent:
            x.close()
    finally:
        p.kill()


def first_process(d):
    """process 1 of a namespace: a command ends with its own number, and SIGTERM reaches the service"""
    box = ["unshare", "--user", "--map-root-user", "--pid", "--fork", "--kill-child"]
    if subprocess.run([*box, "true"], stderr=subprocess.DEVNULL).returncode:
        print("  no namespaces here: process 1 is not tried")
        return
    assert subprocess.run([*box, PROGRAM, "count-nothing"], stderr=subprocess.DEVNULL).returncode == 2
    sock = os.path.join(d, "one.sock")
    p = subprocess.Popen([*box, "sh", "-c", 'exec "$0" serve --socket "$1"', PROGRAM, sock], stderr=subprocess.PIPE, text=True)
    try:
        assert "ready" in p.stderr.readline()
        with open("/proc/%d/task/%d/children" % (p.pid, p.pid)) as f:
            os.kill(int(f.read().split()[0]), signal.SIGTERM)
        assert p.wait(60) == 0
    finally:
        p.kill()


def main():
    assert subprocess.run([PROGRAM, "version"], stdout=subprocess.DEVNULL).returncode == 0
    assert subprocess.run([PROGRAM, "health", "--socket", "/nothing/there"], stderr=subprocess.DEVNULL).returncode == 1
    assert subprocess.run([PROGRAM, "serve", "--what"], stderr=subprocess.DEVNULL).returncode == 2
    for test in service, port, first_process:
        with tempfile.TemporaryDirectory() as d:
            test(d)
    print("smoke_docker: ok")


if __name__ == "__main__":
    main()
