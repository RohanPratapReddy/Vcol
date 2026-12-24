"""SQL, MongoDB and Redis commands on a database file, through the installed package: python smoke_db.py"""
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
        assert d.exec("SELECT price FROM t WHERE price < ?", [10**20], style="sqlite")["rows"] == [(decimal.Decimal("12.50"),)]
        d.begin()
        d.exec("DELETE FROM t")
        d.rollback()
        assert d.exec("SELECT count(*) FROM t")["rows"] == [(2,)]
        assert bad(d.exec, "INSERT INTO t (id) VALUES (1)").code < 0
        assert isinstance(bad(d.exec, "SELECT $1", [object()]), TypeError) and isinstance(bad(d.exec, "SELECT 1", style="x"), ValueError)
        for _ in range(200):  # leaks show with a build for them
            bad(d.exec, "SELECT $1, $2", ["a", object()])


def mongo(p):
    with vcol.Db(p, create=True) as d:
        d.mongo({"insert": "o", "documents": [{"_id": 1, "a": "x"}, {"_id": 2, "a": "y"}]})
        got = d.mongo({"find": "o", "filter": {"a": "y"}})["cursor"]["firstBatch"]
        assert len(got) == 1 and got[0]["a"] == "y", got
        assert bad(d.mongo, {"nothing": 1}).code < 0


def redis(p, sync):
    with vcol.Db(p, create=True) as d:
        with d.redis(sync) as r:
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
        r = d.redis()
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


with tempfile.TemporaryDirectory() as t:
    sql(os.path.join(t, "s.vcol"))
    threads(os.path.join(t, "t.vcol"))
    mongo(os.path.join(t, "m.vcol"))
    for s in ("each", "always", "everysec", "no"):
        redis(os.path.join(t, s + ".vcol"), s)
print("smoke_db: OK", sys.version.split()[0])
