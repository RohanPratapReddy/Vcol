"""SQL, document and key commands on a database file, through the installed package: python smoke_db.py"""
import datetime, decimal, os, sys, tempfile, threading, time
import vcol


def bad(call, *args, **kw):
    try:
        call(*args, **kw)
    except Exception as e:
        return e
    raise AssertionError("an error was expected")


def sql(p):
    with vcol.Db(p, create=True) as d:
        d.exec("CREATE TABLE t (id serial PRIMARY KEY, name text, price numeric(30,2), ok boolean, f double precision, day date, raw bytea, doc json)")
        v = ["\u00fc\n'x", decimal.Decimal("12.50"), True, 0.1, datetime.date(2026, 12, 24), b"\0\xff", {"a": [1, None]}]
        r = d.exec("INSERT INTO t (name, price, ok, f, day, raw, doc) VALUES ($1,$2,$3,$4,$5,$6,$7), (NULL,NULL,NULL,NULL,NULL,NULL,NULL)", v)
        assert (r["changed"], r["last_id"]) == (2, 2), r
        r = d.exec("SELECT * FROM t ORDER BY id")
        assert r["columns"][:2] == ["id", "name"] and r["rows"] == [(1, *v[:4], "2026-12-24", *v[5:]), (2,) + (None,) * 7], r
        assert d.exec("SELECT price FROM t WHERE price < ?", [10**20])["rows"] == [(decimal.Decimal("12.50"),)]
        d.begin()
        d.exec("DELETE FROM t")
        d.rollback()
        assert d.exec("SELECT count(*) FROM t")["rows"] == [(2,)]
        assert bad(d.exec, "INSERT INTO t (id) VALUES (1)").code < 0
        assert isinstance(bad(d.exec, "SELECT $1", [object()]), TypeError) and isinstance(bad(d.exec, "SELECT 1", style="x"), TypeError)
        for _ in range(200):  # leaks show with a build for them
            bad(d.exec, "SELECT $1, $2", ["a", object()])


def doc(p):
    with vcol.Db(p, create=True) as d:
        d.doc({"insert": "o", "documents": [{"_id": 1, "a": "x"}, {"_id": 2, "a": "y"}]})
        got = d.doc({"find": "o", "filter": {"a": "y"}})["cursor"]["firstBatch"]
        assert len(got) == 1 and got[0]["a"] == "y", got
        assert bad(d.doc, {"nothing": 1}).code < 0


def keys(p, sync):
    with vcol.Db(p, create=True) as d:
        with d.keys(sync) as r:
            assert "another" in str(bad(d.tables))
            with r.connect() as a, r.connect() as b:
                assert a.run("SET", "k", b"\0\xff") == "OK" and b.run("GET", "k") == b"\0\xff"
                assert str(bad(b.run, "LPUSH", "k", 1)).startswith("WRONGTYPE")
                assert len(b.run("SUBSCRIBE", "c", "d")) == 2
                a.run("PUBLISH", "c", "hello")
                assert b.messages() == [[b"message", b"c", b"hello"]] and b.messages() == []
                assert bad(r.close)
                got = []

                def wait():
                    with r.connect() as c:
                        got.append(c.run("BLPOP", "l", 10))

                t = threading.Thread(target=wait)
                t.start()
                time.sleep(0.05)
                a.run("RPUSH", "l", 7)
                t.join()
                assert got == [[b"l", b"7"]], got
                a.run("HELLO", 3)
                a.run("HSET", "h", "f", 1.5)
                assert a.run("HGETALL", "h") == {b"f": b"1.5"}
        assert any(t["name"] == "keys" for t in d.tables()) or "db0" in [x["name"] for x in d.databases()]
    with vcol.Db(p) as d:
        r = d.keys()
        assert r.connect().run("STRLEN", "k") == 2
        del r  # gives the Db back
        d.tables()


def threads(p):
    """one Table in many threads: each call gives the right values or says that the table is in use"""
    with vcol.Db(p, create=True) as d:
        d.exec("CREATE TABLE t (v bigint)")
        d.exec("INSERT INTO t VALUES " + ",".join("(%d)" % k for k in range(20000)))
    want, wrong, good = list(range(20000)), [], []
    with vcol.Table(p) as t:

        def read():
            for _ in range(40):
                try:
                    got = t.read_column("v")
                except RuntimeError as e:
                    if "another thread" not in str(e):
                        wrong.append(e)
                    continue
                (good if list(got) == want else wrong).append(1)

        ts = [threading.Thread(target=read) for _ in range(6)]
        [x.start() for x in ts]
        [x.join() for x in ts]
        assert list(t.read_column("v")) == want
    assert good and not wrong, (len(good), wrong[:3])


def programs(path):
    with vcol.Db(path, create=True) as d:
        text = "CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END"
        assert d.check_program(text)["ok"] and not d.check_program(text.replace("RETURN 1", "RETRUN 1"))["ok"]
        d.save_program(text)
        s = d.programs(True)
        assert s["approved"] and [x["name"] for x in s["objects"]] == ["f"] and d.exec("SELECT f()")["rows"] == [(1,)]
        d.approve_programs(s["hash"])
        bad(d.save_program, text, 0)
        assert d.look_at_program("SELECT x FROM nowhere")["missing"][0]["name"] == "nowhere"
        assert "FUNCTION g(" in d.set_program("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END", {"name": "g"})["text"]
        assert d.program_changes()["objects"] == [] and isinstance(d.program_uses("table", "t")["uses"], list)
        bad(d.alter_program, {"kind": "function", "name": "f"})
        bad(d.import_programs, "SELECT 1")
        bad(d.change_rights, "GRANT select ON * TO nobody")
        assert d.sheet({"do": "list"})["sheets"] == []; bad(d.sheet, {"do": "get", "name": "none"})
        d.texts({"do": "save", "text": "KEY set written 1; KEY get written"}); assert d.texts({"do": "run"})["done"] == 2; d.texts({"do": "drop"})
        d.exec("CREATE TABLE seen (v int)"); d.exec("INSERT INTO seen VALUES (1), (2), (3)")
        d.sheet({"do": "save", "name": "Late", "table": "seen", "sheet": {"parameters": {"n": 1}, "steps": [{"do": "filter", "where": "=[v]>n"}]}})
        assert vcol.blocks({"sheet": "Late"}, path)["rows"] == [[2], [3]] and vcol.blocks({"sheet": "Late", "parameters": {"n": 2}}, path)["rows"] == [[3]]
        d.sheet({"do": "drop", "name": "Late"}); d.exec("DROP TABLE seen")
        d.begin_trial()
        assert d.end_trial() == {"not_done": []}
        assert d.step({"do": "start", "text": "SELECT 7", "ms": 5000})["commands"][0]["rows"] == [[7]]
        bad(d.approve_programs, "00")
        bad(d.login, "a", "b")
        d.exec("CREATE USER a PASSWORD 'long enough'")
        d.exec("SET RIGHTS passwords")
        d.login("a", "long enough")
        assert "no right" in str(bad(d.exec, "CREATE TABLE z (n int)"))
        d.logout()
        d.drop_program("function", "f")
        assert not [x for x in d.programs()["objects"] if x["kind"] == "function"]


with tempfile.TemporaryDirectory() as t:
    os.environ["VCOL_CONFIG_DIR"] = os.path.join(t, "conf")      # what is approved here is no business of this account
    os.mkdir(os.environ["VCOL_CONFIG_DIR"], 0o700)
    programs(os.path.join(t, "p.vcol"))
    sql(os.path.join(t, "s.vcol"))
    threads(os.path.join(t, "t.vcol"))
    doc(os.path.join(t, "m.vcol"))
    for s in ("each", "always", "everysec", "no"):
        keys(os.path.join(t, s + ".vcol"), s)
print("smoke_db: OK", sys.version.split()[0])
