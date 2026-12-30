"""What the database app does with a file as a whole: who may do what in it, versions with every save, and the cluster its keys belong to. app_file.py PROGRAM [NAME ...]; app_net.py runs it at its end."""
import app_net
from app_net import *

NODE, LOGIN, GRANTS = 31, 29, 38
JOINS, COPY, COPY_ENDS, IS_HERE, WHERE = range(1, 6)
PW = "a long password"


def do(p, what, a=None, b=None, change=True):
    m = one(p.ask(DO, (1, p.file), (2, what), *([(3, a)] if a is not None else []), *([(4, b)] if b is not None else []), *([(5, 1)] if change else []))[-1], 10, b"")
    return json.loads(one(m, 2, b"null") or b"null")


def enter(p, name=None, pw=None):        # both threads of the file have a user of their own
    for change in (False, True):
        do(p, LOGIN, name, pw, change)


def no(code, f, *a, **k):
    try:
        f(*a, **k)
    except Fail as e:
        assert e.code == code, e
        return str(e)
    raise AssertionError("it went through")


def cell(p, sql):
    return p.sql(sql, CHANGE)[0][0]


def here(d, **kw):
    files = os.path.join(d, "files")
    os.makedirs(files, exist_ok=True)
    s = Service(files, env={"VCOL_CONFIG_DIR": os.path.join(d, "conf"), "VCOL_RUN_DIR": os.path.join(d, "run")}, **kw)
    return files, s, Page(s)


def owner(d):                            # a page on this computer is the account that owns the file, until it logs in
    files, s, p = here(d)
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY); INSERT INTO t VALUES (1); CREATE ROLE clerk; CREATE USER ann PASSWORD '%s'; GRANT clerk TO ann" % PW, CHANGE)
    p.sql("CREATE FUNCTION f(x INT) RETURNS INT BEGIN RETURN x + 1; END;", CHANGE)
    do(p, GRANTS, 'GRANT select ON "main"."t" TO clerk;\nGRANT execute ON FUNCTION f TO ann;')
    assert sorted(p.sql("SHOW GRANTS")) == [("ann", "function", "main.f", "execute"), ("clerk", "table", "main.t", "select")], p.sql("SHOW GRANTS")
    no(-1, do, p, GRANTS, "GRANT select ON t TO ann;\nDROP TABLE t;")
    assert len(p.sql("SHOW GRANTS")) == 2 and p.sql("SELECT * FROM t") == [(1,)]      # all of it, or nothing
    assert p.sql("SHOW RIGHTS")[0][0] == "off"
    no(-1, enter, p, "ann", PW)          # there is nothing to log in to
    for mode in ("network", "accounts", "passwords"):
        p.sql("SET RIGHTS " + mode, CHANGE)
        assert p.sql("SHOW RIGHTS")[0][0] == mode and p.sql("SELECT * FROM t") == [(1,)]
        p.sql("INSERT INTO t VALUES (2)", CHANGE)
        p.sql("DELETE FROM t WHERE id = 2", CHANGE)
    no(-4, enter, p, "ann", "another password")
    no(-4, enter, p, "nobody", PW)
    enter(p, "ann", PW)
    assert p.sql("SELECT * FROM t") == [(1,)]
    for q in ("INSERT INTO t VALUES (3)", "SET RIGHTS off", "GRANT insert ON t TO ann", "DROP TABLE t", "SET VERSIONS KEEP ON"):
        no(-4, p.sql, q, CHANGE)
    no(-4, p.sql, "SHOW USERS")
    assert sorted(p.sql("SHOW GRANTS")) == [("ann", "function", "main.f", "execute"), ("clerk", "table", "main.t", "select")]      # also what comes through a role
    q = Page(s, secret=p.secret)         # another page has not logged in
    q.open("a.vcol")
    q.sql("INSERT INTO t VALUES (4)", CHANGE)
    enter(p)
    p.sql("INSERT INTO t VALUES (3)", CHANGE)
    p.sql("SET RIGHTS off", CHANGE)
    assert len(p.sql("SELECT * FROM t")) == 3
    s.end()


def keep(d):                             # a version with every save: the file says whether it is wanted, the page asks for it
    files, s, p = here(d)
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY, a INT); INSERT INTO t VALUES (1, 1)", CHANGE)
    assert cell(p, "SHOW VERSIONS KEEP") == "off"
    p.sql("SET VERSIONS KEEP ON", CHANGE)
    q = Page(s, secret=p.secret)
    q.open("a.vcol")
    assert cell(q, "SHOW VERSIONS KEEP") == "on"
    n = len(p.sql("SHOW VERSIONS FROM t"))
    p.sql("BEGIN IMMEDIATE", CHANGE)
    p.sql("UPDATE t SET a = 2 WHERE id = 1 KEEP VERSION", CHANGE)
    p.sql("INSERT INTO t VALUES (2, 2) KEEP VERSION", CHANGE)
    p.sql("COMMIT", CHANGE)
    v = p.sql("SHOW VERSIONS FROM t")
    assert len(v) > n, v
    p.sql("RESTORE TABLE t TO VERSION %s KEEP VERSION" % min(int(x[0]) for x in v), CHANGE)
    assert p.sql("SELECT * FROM t") == [(1, 1)], p.sql("SELECT * FROM t")
    p.sql("CREATE TABLE seen (n INT); CREATE TRIGGER x AFTER INSERT OR UPDATE OR DELETE ON t BEGIN INSERT INTO seen VALUES (1); END;", CHANGE)
    p.sql("UPDATE t SET a = 9 WHERE id = 1 KEEP VERSION", CHANGE)      # a table with triggers goes back too, and they do not run for it
    p.sql("RESTORE TABLE t TO VERSION %s KEEP VERSION" % max(int(x[0]) for x in p.sql("SHOW VERSIONS FROM t")), CHANGE)
    assert p.sql("SELECT * FROM t") == [(1, 1)] and p.sql("SELECT count(*) FROM seen") == [(1,)]
    p.sql("SET VERSIONS KEEP OFF", CHANGE)
    assert cell(q, "SHOW VERSIONS KEEP") == "off"
    for bad in ("SET VERSIONS KEEP", "SET VERSIONS KEEP 3", "SET VERSIONS ON", "SHOW VERSIONS KEEP t"):
        no(-1, p.sql, bad, CHANGE)
    s.end()


def nodes(d):                            # files of this computer are nodes; which file is meant is said by folder and name, and only files of the app's folders can be
    files, s, p = here(d)
    os.makedirs(d + "/other")
    for f in (files + "/b.vcol", files + "/c.vcol", d + "/other/x.vcol"):
        assert not subprocess.run([VCOL, "init", f], capture_output=True).returncode
    p.open("a.vcol", create=True)
    for k in range(40):
        p.sql("KEY SET k%d v%d" % (k, k), CHANGE)
    node = lambda *f, page=p: json.loads(one(one(page.ask(NODE, (1, page.file), *f)[-1], 10), 2))
    p.sql("CLUSTER MODE files", CHANGE)
    r = node((2, JOINS), (4, "b.vcol"), (6, "second"))
    assert r["said"] == "OK", r
    assert d not in json.dumps(node((2, WHERE)))
    assert sorted(x["path"] for x in node((2, WHERE))) == ["a.vcol", "b.vcol"], node((2, WHERE))
    for path in ("../other/x.vcol", d + "/other/x.vcol", "", "no.vcol", "b.vcol"):
        assert d not in str(refused(p.ask, NODE, (1, p.file), (2, JOINS), (4, path)))
    refused(p.ask, NODE, (1, p.file), (2, JOINS), (3, 7), (4, "c.vcol"))
    refused(p.ask, NODE, (1, p.file), (2, 9), (4, "c.vcol"))
    refused(p.ask, NODE, (1, p.file + 50), (2, WHERE))
    refused(p.sql, "CLUSTER MEET '%s/other/x.vcol'" % d, CHANGE)       # and not by a command either
    assert cell(p, "CLUSTER MOVESLOTS '0-16383' 'second'") == "OK"
    q = Page(s, secret=p.secret)
    q.open("b.vcol")
    assert int(cell(q, "KEY DBSIZE")) == 40 and int(cell(p, "KEY DBSIZE")) == 0
    q.close()
    os.rename(files + "/b.vcol", files + "/moved.vcol")
    assert "keys of its own" in str(refused(p.ask, NODE, (1, p.file), (2, IS_HERE), (4, "moved.vcol"), (5, "second")))      # without what belongs to it, it does not know its cluster
    for x in (["out", "b.qvcol", "moved.qvcol"], ["drop", "b.qvcol", "--yes"]):
        r = subprocess.run([VCOL, "config", *x], capture_output=True, text=True, cwd=files)
        assert not r.returncode, r.stderr
    r = node((2, IS_HERE), (4, "moved.vcol"), (5, "second"))
    assert sorted(x["path"] for x in node((2, WHERE))) == ["a.vcol", "moved.vcol"], (r, node((2, WHERE)))
    s.end()


def outside(d):                          # a file whose cluster was made elsewhere names a file outside the folders: it is not opened, and not named
    files, s, p = here(d)
    os.makedirs(d + "/other")
    for f in (files + "/a.vcol", d + "/other/x.vcol"):
        assert not subprocess.run([VCOL, "init", f], capture_output=True).returncode
    e = {**os.environ, "VCOL_CONFIG_DIR": os.path.join(d, "conf")}
    for q in ("CLUSTER MODE files", "CLUSTER MEET '%s/other/x.vcol' 'far'" % d, "CLUSTER MOVESLOTS '0-16383' 'far'"):
        r = subprocess.run([VCOL, "sql", files + "/a.vcol", q], capture_output=True, text=True, env=e)
        assert not r.returncode and "ERR" not in r.stdout, r
    was = os.stat(d + "/other/x.vcol").st_mtime_ns
    p.open("a.vcol")
    said = str(refused(p.sql, "KEY SET a b", CHANGE))
    w = json.loads(one(one(p.ask(NODE, (1, p.file), (2, WHERE))[-1], 10), 2))
    assert d not in json.dumps(w) and any(x["folder"] < 0 for x in w), w
    try:
        assert "OK, but" in cell(p, "CLUSTER NAME 'far' 'farther'")
    except Fail as x:
        assert d not in str(x), x
    assert os.stat(d + "/other/x.vcol").st_mtime_ns == was, said
    s.end()


def key_of(d):                           # without a key of its own a computer is no node; where the key would lie is not told
    files, s, p = here(d)
    p.open("a.vcol", create=True)
    e = str(refused(p.sql, "CLUSTER MODE net 'db.example:7070/a.vcol#%s'" % ("ab" * 32), CHANGE))
    assert "keygen" in e and d not in e, e
    s.end()


def from_afar(d):                        # the same over a server: nobody is the owner there
    t, w, s, p, fp, pub = world(d, rights="rwup")
    p.open("a.vcol", create=True)
    p.sql("CREATE TABLE t (id INT PRIMARY KEY); INSERT INTO t VALUES (1); CREATE USER ann PASSWORD '%s'; CREATE USER boss PASSWORD '%s'" % (PW, PW), CHANGE)
    do(p, GRANTS, "GRANT all, grant ON * TO boss;\nGRANT select ON t TO ann;")
    refused(p.ask, NODE, (1, p.file), (2, WHERE))
    refused(p.ask, NODE, (1, p.file), (2, JOINS), (4, "b.vcol"))
    no(-1, p.sql, "SET RIGHTS passwords", CHANGE)      # nobody could switch it off again from there: one who can has to be named
    turn = "SET RIGHTS passwords AS %s PASSWORD '%s'"
    no(-4, p.sql, turn % ("boss", "another password"), CHANGE)
    no(-1, p.sql, turn % ("ann", PW), CHANGE)
    assert p.sql("SHOW RIGHTS")[0][0] == "off"
    p.sql(turn % ("boss", PW), CHANGE)
    assert p.sql("SHOW RIGHTS")[0][0] == "passwords"
    enter(p, "boss", PW)
    p.sql("SET RIGHTS off", CHANGE)
    p.sql("SET RIGHTS passwords AS boss PASSWORD '%s'" % PW, CHANGE)
    enter(p)
    assert PW.encode() not in b"".join(open(os.path.join(w, f), "rb").read() for w, _, fs in os.walk(t.root) for f in fs)      # it stands nowhere
    no(-4, p.sql, "SELECT * FROM t")
    no(-4, enter, p, "ann", "another password")
    enter(p, "ann", PW)
    assert p.sql("SELECT * FROM t") == [(1,)]
    no(-4, p.sql, "INSERT INTO t VALUES (2)", CHANGE)
    enter(p, "boss", PW)
    p.sql("INSERT INTO t VALUES (2)", CHANGE)
    assert len(p.sql("SHOW GRANTS")) == 2
    enter(p)
    no(-4, p.sql, "SELECT * FROM t")
    s.end()
    t.end()


NET = {f.__name__: f for f in (owner, keep, nodes, outside, key_of, from_afar)}
if __name__ == "__main__":
    sys.exit(app_net.main(NET))
