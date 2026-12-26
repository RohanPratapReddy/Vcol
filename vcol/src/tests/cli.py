"""The program vcol, command by command: python cli.py PATH_OF_VCOL [WRAPPER ...]     (WRAPPER: for example valgrind -q --error-exitcode=99 --leak-check=full)

Only the standard library is needed. Works in a folder of its own below $TMPDIR."""
import json, os, re, shutil, signal, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

VCOL = os.path.abspath(sys.argv[1])
WRAP = sys.argv[2:]
WINDOWS = os.name == "nt"
OK, NONE, USAGE, FAIL, NOTFOUND, BUSY, CORRUPT, PERM, DATA = range(9)


class T:
    """a folder, and calls of the program in it"""

    def __init__(self, base, name):
        self.dir = os.path.join(base, name)
        os.mkdir(self.dir)

    def __call__(self, *args, code=OK, data=None, env=None, raw=False, idle=False):
        e = dict(os.environ, **(env or {}))
        r = subprocess.run([*WRAP, VCOL, *args], cwd=self.dir, input=data.encode() if isinstance(data, str) else data if data is not None else b"", capture_output=True, env=e, timeout=600)
        self.err = r.stderr.decode("utf-8", "replace")
        assert "did nothing here" not in self.err and "was not used" not in self.err or idle, self.err
        assert r.returncode == code, "vcol %s: ended with %d, not %d\n%s%s" % (" ".join(args), r.returncode, code, r.stdout.decode("utf-8", "replace"), self.err)
        return r.stdout if raw else r.stdout.decode("utf-8")

    def rows(self, *args, **kw):
        return [json.loads(x) for x in self(*args, "--json", **kw).splitlines()]

    def path(self, name):
        return os.path.join(self.dir, name)

    def exists(self, name):
        return os.path.lexists(self.path(name))

    def write(self, name, text):
        with open(self.path(name), "wb") as f:
            f.write(text if isinstance(text, bytes) else text.encode())


CSV = 'id,name,price,note\n1,Ann,9.5,first\n2,Bob,12.25,\n3,"M\u00fcller, K",100,"say ""hi"""\n4,\u0414\u0438\u043c\u0430,7,x\n'


def usage(v):
    assert "cat" in v("help") and "vcol cat" in v("help", "cat") and v("version").startswith("vcol ")
    v(code=USAGE)
    v("hed", "x", code=USAGE)
    assert "'head'" in v.err
    v("cat", code=USAGE)
    v("cat", "--nope", "x", code=USAGE)
    v("cat", "missing.vcol", code=NOTFOUND)
    v("sql", "missing.vcol", "SELECT 1", code=NOTFOUND)
    names = re.findall(r"^  (\w+) ", v("help"), re.M)
    assert len(names) > 45
    for n in names:
        assert ("vcol " + n) in v("help", n)
        assert v("__complete", "=" + n[:2]).split().count(n) == 1
    assert "--where" in v("__complete", "=--wh", "cat")
    for s in "bash", "zsh", "fish", "powershell":
        assert "__complete" in v("completion", s)
    assert json.loads(v("version", "--all").splitlines()[-1])["read"] is True


def look(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    v("import", "p.csv", "p.vcol", code=DATA)
    rows = v.rows("cat", "p.vcol")
    assert [r["name"] for r in rows] == ["Ann", "Bob", "M\u00fcller, K", "\u0414\u0438\u043c\u0430"] and rows[1]["note"] is None and rows[2]["note"] == 'say "hi"'
    assert v("cat", "p.vcol", "--tsv").splitlines()[2] == "2\tBob\t12.25\t\\N"
    assert v("cat", "p.vcol", "--csv").splitlines()[2:4] == ["2,Bob,12.25,", '3,"M\u00fcller, K",100.0,"say ""hi"""']
    assert v("cat", "p.vcol", "--csv", "--no-header", "-c", "id").split() == ["1", "2", "3", "4"]
    assert "null" in v("cat", "p.vcol", "--grid")
    assert len(v.rows("head", "-2", "p.vcol")) == 2 and v.rows("tail", "-1", "p.vcol")[0]["id"] == 4 and v.rows("cat", "p.vcol", "--skip", "1", "-m", "1")[0]["id"] == 2
    assert len(v.rows("head", "p.vcol", "--sample", "-n", "3")) == 3
    assert [r["row"] for r in v.rows("find", "p.vcol", "-w", "price >= 9 and price < 50")] == [0, 1]
    assert [r["id"] for r in v.rows("cat", "p.vcol", "-w", "id = 1 or id = 4")] == [1, 4]
    assert [r["id"] for r in v.rows("cat", "p.vcol", "-w", "note is null")] == [2] and [r["id"] for r in v.rows("cat", "p.vcol", "-w", "id between 2 and 3")] == [2, 3]
    assert [r["id"] for r in v.rows("cat", "p.vcol", "-w", "name ^= A")] == [1] and [r["id"] for r in v.rows("cat", "p.vcol", "-w", "id gt 1", "-w", "id lt 3")] == [2]
    v("find", "p.vcol", "-w", "id = 99", code=NONE)
    v("cat", "p.vcol", "-w", "id =", code=USAGE)
    v("cat", "p.vcol", "-w", "zz = 1", code=DATA)
    assert [r["id"] for r in v.rows("grep", "-i", "^ANN|\u0438", "p.vcol")] == [1, 4]
    assert [r["id"] for r in v.rows("grep", "[A-C]o+b$", "p.vcol")] == [2] and [r["id"] for r in v.rows("grep", "-F", "12.25", "p.vcol")] == [2]
    assert v("grep", "--count", "-v", "zzz", "p.vcol").strip() == "4"
    v("grep", "zzz", "p.vcol", code=NONE)
    v("grep", "(", "p.vcol", code=USAGE)
    v("grep", "[a", "p.vcol", code=USAGE)
    assert v.rows("wc", "p.vcol")[0]["rows"] == 4 and v.rows("wc", "p.vcol", "-w", "id > 2")[0]["rows"] == 2
    assert [c["column"] for c in v.rows("schema", "p.vcol")] == ["id", "name", "price", "note"]
    assert v.rows("ls", ".")[0]["kind"] == "table" and v.rows("file", "p.vcol")[0]["kind"] == "vcol: table"
    v("file", "p.csv", code=NONE)
    v("code", "p.vcol", code=DATA)
    code = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))), ".dmp", "conformance", "code.vcol")
    if os.path.exists(code):
        out = v("code", code)
        assert out.splitlines()[0] == "row 0" and "Shop.total  23 words, at most 3 values" in out and "another language" in out, out
        out = v("code", code, "Shop.total", "--row", "0")
        assert "next -> 13" in out and "get attribute  prices" in out and "const  method Shop.total.<lambda>" in out and "catch 3 .. 6 -> 17" in out, out
        assert v("code", code, "Shop.total", "--touches", "--row", "0").splitlines() == ["attributes and methods", "  prices"]
        v("code", code, "nobody", code=NONE)
        v("code", code, "--row", "9", code=USAGE)
    assert json.loads(v("stat", "p.vcol", "--json"))["rows"] == 4 and v.rows("du", "p.vcol")[0]["bytes"] == os.path.getsize(v.path("p.vcol"))
    v("cat", "p.vcol", "-o", "p.vcol", code=USAGE)
    v("cat", "p.vcol", "-o", "out.csv", "--csv")
    assert open(v.path("out.csv"), encoding="utf-8").read().startswith("id,name")
    assert v("get", "p.vcol", "-c", "name", "--row", "1") == "Bob"
    v("get", "p.vcol", "-c", "note", "--row", "1", code=NONE)
    v("get", "p.vcol", "-c", "name", "--row", "9", code=USAGE)
    assert "library" in (v("wc", "p.vcol", "--metrics") and v.err)
    v.write("bad.vcol", "this is no table")
    v("cat", "bad.vcol", code=CORRUPT)


def change(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol", "--optimize", "2")
    assert v.rows("ls", ".")[0]["kind"] == "table"
    v("set", "p.vcol", "price=1.5", "note:=null", "-w", "id = 1", "--keep", "--label", "one")
    assert v.rows("cat", "p.vcol")[0] == {"id": 1, "name": "Ann", "price": 1.5, "note": None}
    assert v.rows("log", "p.vcol")[0]["label"] == "one" and v.rows("cat", "p.vcol", "--at", "1")[0]["price"] == 9.5
    v("rm", "p.vcol", "-w", "id = 2", code=USAGE)
    assert len(v.rows("cat", "p.vcol")) == 4
    v("rm", "p.vcol", "-w", "id = 2", "--dry-run")
    v("rm", "p.vcol", "-w", "id = 2", "--keep")
    assert [r["id"] for r in v.rows("cat", "p.vcol")] == [1, 3, 4]
    assert json.loads(v("diff", "p.vcol", "--from", "1"))["rows_removed"] == [1]
    v("restore", "p.vcol", "1", "--keep")
    assert [r["price"] for r in v.rows("cat", "p.vcol")] == [9.5, 12.25, 100, 7]
    v("versions", "p.vcol", "--pack")
    v("versions", "p.vcol", "--drop-before", "99", "-y")
    v("fold", "p.vcol")
    v("set", "p.vcol", "price=abc", "--all", "-y", code=DATA)
    v("set", "p.vcol", "price", "--all", "-y", code=USAGE)
    v("set", "p.vcol", "price=1", code=USAGE)
    v("append", "p.vcol", data='{"id":9,"name":"Neu","price":3}\n')
    assert v.rows("tail", "-1", "p.vcol")[0] == {"id": 9, "name": "Neu", "price": 3, "note": None}
    v("append", "p.vcol", "--key", "id", data="id,name,price,note\n9,Alt,4,\n")
    assert [r["name"] for r in v.rows("tail", "-1", "p.vcol")] == ["Alt"] and v.rows("wc", "p.vcol")[0]["rows"] == 5
    v("cp", "p.vcol", "q.vcol")
    v("diff", "p.vcol", "q.vcol")
    v("cp", "p.vcol", "q.vcol", code=DATA)
    v("set", "q.vcol", "name=zz", "--row", "0")
    assert v.rows("diff", "p.vcol", "q.vcol", code=NONE) == [{"row": 0, "column": "name", "first": "Ann", "second": "zz"}]
    v("mv", "q.vcol", "note", "remark")
    v("rm", "q.vcol", "-c", "remark", "-y")
    assert [c["column"] for c in v.rows("schema", "q.vcol")] == ["id", "name", "price"]
    v.write("e.csv", "extra\n1\n2\n3\n4\n5\n")
    v("paste", "q.vcol", "e.csv")
    assert v.rows("tail", "-1", "q.vcol")[0]["extra"] == 5
    v("merge", "m.vcol", "p.vcol", "p.vcol")
    assert v.rows("wc", "m.vcol")[0]["rows"] == 10
    v("split", "m.vcol", "part", "-n", "4")
    assert [r["rows"] for r in v.rows("wc", *sorted(x for x in os.listdir(v.dir) if x.startswith("part-")))] == [4, 4, 2, 10]
    v("cp", "p.vcol", "k.vcol", "--mask", "name=last1,price=null", "-c", "name,price")
    assert v.rows("cat", "k.vcol")[0] == {"name": "**n", "price": None}
    v("cp", "p.vcol", "k2.vcol", "--mask", "name=hash", code=USAGE)
    v("scope", "p.vcol", "s", "-c", "price", "-w", "id > 1")
    assert "s" in json.loads(v("scope", "p.vcol"))
    v("scope", "p.vcol", "s", "--drop")
    v("touch", "p.vcol")
    v.write("small.csv", "id,name,price,note\n5,x,1,y\n")
    v("import", "small.csv", "small.vcol")
    v("append", "p.vcol", "small.vcol")
    assert v.rows("tail", "-1", "p.vcol")[0]["id"] == 5
    os.mkdir(v.path("ds"))
    v("cp", "p.vcol", "ds/a.vcol")
    v("cp", "p.vcol", "ds/b.vcol")
    v("dataset", "ds", "add", "a.vcol", "b.vcol", "--id", "d1")
    v("dataset", "ds", "add", "a.vcol", "--id", "d1")
    v("dataset", "ds", "compact")
    assert [r["rows"] for r in v.rows("dataset", "ds")] == [12]
    v("dataset", "ds", "vacuum", "--older", "0", "-y")
    assert len([x for x in os.listdir(v.path("ds")) if x.endswith(".vcol")]) == 1


def database(v):
    v.write("o.csv", "id,name,price\n1,Ann,9.5\n2,Bob,12.25\n3,Cy,100\n")
    v("init", "s.vcol")
    v("cat", "s.vcol", code=NOTFOUND)
    v("sql", "s.vcol", "CREATE TABLE c (id int primary key, n text not null default 'x;y')")
    assert v("cat", "s.vcol", "--csv").split() == ["id,n"] and v.rows("wc", "s.vcol")[0]["rows"] == 0 and len(v.rows("schema", "s.vcol")) == 2
    v("append", "s.vcol", data='{"id":8}\n')
    assert v.rows("cat", "s.vcol") == [{"id": 8, "n": "x;y"}]
    v("append", "s.vcol", "--key", "id", data="id,n\n8,eight\n9,nine\n")
    assert [r["n"] for r in v.rows("cat", "s.vcol")] == ["eight", "nine"]
    v("append", "s.vcol", data='{"id":8}\n', code=DATA)
    v.write("a.csv", "id,n\n10,a\n")
    v("import", "a.csv", "a.vcol")
    v("append", "s.vcol", "a.vcol")
    assert [r["id"] for r in v.rows("cat", "s.vcol")] == [8, 9, 10], "rows of a .vcol file go into the table"
    v("import", "o.csv", "s.vcol")
    v("cat", "s.vcol", code=USAGE)
    v("cat", "s.vcol", "-t", "nix", code=NOTFOUND)
    assert [r["table"] for r in v.rows("ls", "s.vcol")] == ["c", "o"]
    v("set", "s.vcol", "-t", "c", "n=zz", "-w", "id = 8")
    v("set", "s.vcol", "-t", "c", "id=9", "--row", "0", code=DATA)
    v("rm", "s.vcol", "-t", "c", "-w", "id = 9", "-y")
    assert v.rows("cat", "s.vcol", "-t", "main.c") == [{"id": 8, "n": "zz"}, {"id": 10, "n": "a"}]
    v("set", "s.vcol", "-t", "c", "n=kept", "--row", "0", "--keep")
    assert v.rows("cat", "s.vcol", "-t", "c", "--at", "1")[0]["n"] == "zz"
    v("rules", "s.vcol", "-t", "o", '{"key":["id"]}')
    assert json.loads(v("rules", "s.vcol", "-t", "o"))["key"] == ["id"]
    v("rules", "s.vcol", "-t", "o", "{", code=USAGE)
    v("note", "s.vcol", '{"views":{"v":"SELECT 1"}}')
    assert "views" in json.loads(v("note", "s.vcol"))
    v("note", "s.vcol", "--remove")
    v("note", "s.vcol", code=NONE)
    v("db", "s.vcol", "create", "zwei")
    v("db", "s.vcol", "rename", "zwei", "two")
    v("import", "o.csv", "s.vcol", "-t", "two.o2")
    assert len(v.rows("cat", "s.vcol", "-t", "o2", "--db", "two")) == 3
    v("db", "s.vcol", "detach", "two", "two.vcol")
    v("db", "s.vcol", "attach", "two.vcol", "--db", "two", "--as", "drei")
    v("db", "s.vcol", "drop", "drei", code=USAGE)
    v("db", "s.vcol", "drop", "drei", "-y")
    v("db", "s.vcol", "wal", "on")
    v("sql", "s.vcol", "INSERT INTO c VALUES (5, 'wal')")
    v("checkpoint", "s.vcol")
    v("db", "s.vcol", "wal", "off")
    v("backup", "s.vcol", "b.vcol")
    v("vacuum", "s.vcol")
    v("vacuum", "s.vcol", "small.vcol")
    v("verify", "s.vcol", "b.vcol", "small.vcol")
    v("db", "s.vcol", "to-plain", "o", "plain.vcol")
    assert len(v.rows("cat", "plain.vcol")) == 3
    v("cp", "s.vcol", "c2.vcol", "-t", "c")
    assert len(v.rows("cat", "c2.vcol")) == 3
    v("mv", "s.vcol", "o", "oo", "--rename-table")
    v("mv", "s.vcol", "-t", "oo", "name", "nm")
    v("fold", "s.vcol", "-t", "oo", "--storage", '{"layout":"chunked"}')
    v("rm", "s.vcol", "--drop", "-t", "oo", "-y")
    assert [r["table"] for r in v.rows("ls", "s.vcol")] == ["c"]
    json.loads(v("stat", "s.vcol", "--json"))
    v("sql", "s.vcol", "--tx", "INSERT INTO c VALUES (70,'t'); UPDATE c SET n = 'u' WHERE id = 70; SELECT * FROM c")
    left = [x for x in os.listdir(v.dir) if "\x1f" in x or ".read-" in x or ".stage-" in x]
    assert not left, left


def queries(v):
    v("init", "s.vcol")
    assert v("sql", "s.vcol", "CREATE TABLE c (id int primary key, n text); INSERT INTO c VALUES (1,'a;''b'),(2,$$x;y$$); -- end\nSELECT * FROM c", "--csv").splitlines() == ["id,n", "1,a;'b", "2,x;y"]
    assert v.rows("sql", "s.vcol", "SELECT id FROM c WHERE id = $1 OR n = $2", "-p", "1", "-p", "x;y") == [{"id": 1}, {"id": 2}]
    assert v.rows("sql", "s.vcol", "SELECT 1.5 AS a, true AS b, null AS c, $1 AS d", "-p", "text:42") == [{"a": 1.5, "b": True, "c": None, "d": "42"}]
    assert v.rows("sql", "s.vcol", "-s", "mysql", "SELECT `id` FROM c # hey ; ' \n WHERE n = 'a;\\'b'") == [{"id": 1}]
    assert v.rows("sql", "s.vcol", "-s", "sqlite", "SELECT [id] FROM c LIMIT 1") == [{"id": 1}]
    v("sql", "s.vcol", "-s", "oracle", "SELECT 1", code=USAGE)
    v("sql", "s.vcol", "SELECT 'open", code=USAGE)
    v("sql", "s.vcol", "SELECT /* open", code=USAGE)
    v("sql", "s.vcol", "'", code=USAGE)
    assert v("sql", "s.vcol", "SELECT 1 AS a; SELEC 2; SELECT 3 AS a", "--csv", code=USAGE).split() == ["a", "1"]
    assert v("sql", "s.vcol", "--keep-going", "SELECT 1 AS a; SELEC 2; SELECT 3 AS a", "--csv", code=USAGE).split() == ["a", "1", "a", "3"]
    v("sql", "s.vcol", "--tx", "INSERT INTO c VALUES (3,'c'); INSERT INTO c VALUES (3,'dup')", code=DATA)
    assert v.rows("wc", "s.vcol")[0]["rows"] == 2
    v.write("f.sql", b"\xef\xbb\xbfINSERT INTO c VALUES (3,'c');\r\nSELECT count(*) AS n FROM c;\r\n")
    assert v.rows("sql", "s.vcol", "-f", "f.sql") == [{"n": 3}]
    assert v.rows("sql", "s.vcol", data="SELECT count(*) AS n FROM c") == [{"n": 3}]
    v("sql", "s.vcol", "--read-only", "DELETE FROM c", code=PERM)
    v("doc", "s.vcol", "db.p.insertMany([{_id: 1, a: 'x', d: ISODate('2026-01-01T00:00:00Z'), l: NumberLong('5'), n: [1,2,]}, {_id: 2, a: 'it\\'s'}, {\"_id\": 3, a: -1.5e3}])")
    assert [d["_id"] for d in map(json.loads, v("doc", "s.vcol", "db.p.find({_id: {$gt: 1}}).sort({_id: -1}).limit(5)").splitlines())] == [3, 2]
    assert json.loads(v("doc", "s.vcol", "db.p.find({a: /^X/i})")) == {"_id": 1, "a": "x", "d": {"$date": "2026-01-01T00:00:00.000Z"}, "l": 5, "n": [1, 2]}
    assert json.loads(v("doc", "s.vcol", "{count: 'p', query: {}}"))["n"] == 3
    assert json.loads(v("doc", "s.vcol", "db.p.findOneAndUpdate({_id: 2}, {$set: {a: 'q'}}, {returnDocument: 'after'})"))["value"]["a"] == "q"
    assert json.loads(v("doc", "s.vcol", "db.p.aggregate([{$group: {_id: null, s: {$sum: '$_id'}}}])"))["s"] == 6
    v("doc", "s.vcol", "db.p.updateMany({}, {$inc: {k: 1}}); db.p.deleteOne({_id: 3}); db.p.createIndex({a: 1}, {unique: true}); show tables; use main; db['p'].renameCollection('pp')")
    assert "$numberInt" in v("doc", "s.vcol", "db.getCollection('pp').find({_id: 1}, {k: 1})", "--types")
    for bad in "db.p.foo()", "{find: 'p', filter: {", "db.p.find({a: b})", "nonsense", "db.p.deleteMany()", "db.p.find(", "[1", "{a: 'x", "db.", "{'a' 1}", "show", "use", "db.p.find({$date})", "/x", "db[", "{a:/x", "{a:+}", "{a:ISODate(}":
        v("doc", "s.vcol", bad, code=USAGE)
    assert json.loads(v("query", "s.vcol", "{count: 'pp'}"))["n"] == 2 and v.rows("query", "s.vcol", "SELECT count(*) AS n FROM c") == [{"n": 3}]
    v("key", "s.vcol", "SET", "a", "x y")
    assert v("key", "s.vcol", "GET", "a") == "x y\n" and v("key", "--grid", "s.vcol", "GET", "a") == '"x y"\n' and json.loads(v("key", "--json", "s.vcol", "MGET", "a", "no")) == ["x y", None]
    v("key", "s.vcol", "INCR", "a", code=FAIL)
    assert v("key", "s.vcol", data='RPUSH l 1 "2 \\x41" 3\nLRANGE l 0 -1\n') == "3\n1\n2 A\n3\n"
    v("key", "-x", "s.vcol", "SET", "b", data=b"\0\xff\n")
    assert v("key", "s.vcol", "GET", "b", raw=True) == b"\0\xff\n\n"
    v("key", "s.vcol", "SET", "--odd", "-1")
    assert v("key", "s.vcol", "GET", "--odd") == "-1\n"
    out = v("shell", "s.vcol", data="SELECT id\nFROM c\nWHERE id < 2;\n\\doc\ndb.pp.countDocuments({})\n\\key\nGET a\n\\sql\n\\d\n\\d c\n\\l\n\\use main\n\\csv\nSELECT 7 AS x;\n\\q\nSELECT 8;\n")
    assert '"n":2' in out and "x y" in out and "x\n7\n" in out and "8" not in out.split("x\n7\n")[1]
    v("shell", "s.vcol", data="SELEC;\nSELECT 1;\n", code=USAGE)
    v("cat", "s.vcol", "-t", "c", "-o", "x.txt")
    v("sql", "x.txt", "SELECT 1", code=FAIL)


def convert(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "s.vcol", "-t", "main.people")
    want = v.rows("cat", "s.vcol")
    for to in "csv", "jsonl", "vcol":
        v("export", "s.vcol", "x." + to)
        v("export", "s.vcol", "x." + to, code=DATA)
        v("export", "s.vcol", "x." + to, "--force")
        if to != "vcol":
            v("import", "x." + to, "y_%s.vcol" % to)
            assert v.rows("cat", "y_%s.vcol" % to) == want, to
    assert v("export", "s.vcol", "-w", "id = 1", "-c", "id,name").splitlines() == ["id,name", "1,Ann"]
    v("import", "p.csv", "t.tsv.vcol", "--from", "xml", code=USAGE)
    for kind in "postgres", "mysql", "sqlite", "mongo", "redis":
        v("export", "s.vcol", "d." + kind, "--to", kind)
        if kind != "redis":
            v("import", "d." + kind, "i_%s.vcol" % kind)
            assert len(v.rows("cat", "i_%s.vcol" % kind)) == 4, kind


def options(v):
    """an option works, or it is an error: no command may pass over one"""
    v.write("p.csv", "id,name,price\n1,Ann,9.5\n2,Bob-secret,12.25\n3,Cy-secret,100\n")
    v("import", "p.csv", "p.vcol")
    v("cp", "p.vcol", "safe.vcol", "--safe")
    for n in "good", "wrong":
        v("keygen", n)
    v("keygen", "--secret", "s")
    v("keygen", "--secret", "t")
    v("sign", "safe.vcol", "--inside", "--key", "good.key")
    v("seal", "p.vcol", "p.sealed", "--secret-file", "s.secret")
    want = v.rows("cat", "p.vcol")
    trust, wrong = ("--untrusted", "--key", "good.pub"), ("--untrusted", "--key", "wrong.pub")
    makes = [(["cp", "safe.vcol", "o.vcol"], "o.vcol"), (["merge", "o.vcol", "safe.vcol", "safe.vcol"], "o.vcol")] + [(["export", "safe.vcol", "o." + t, "--to", t], "o." + t) for t in ("csv", "jsonl", "vcol", "postgres", "mysql", "sqlite", "redis", "mongo")]
    for args, out in makes:  # 1. what checks a file from others does so everywhere
        r = subprocess.run([*WRAP, VCOL, *args, *wrong], cwd=v.dir, capture_output=True)
        assert r.returncode not in (OK, USAGE) and not os.path.exists(v.path(out)), (args, r.returncode, r.stderr)
        v(*args, "--key", "good.pub", code=USAGE)
        v(*args, *trust, "--at", "1", code=USAGE)
        v(*args, *trust)
        assert os.path.exists(v.path(out)), args
        if out == "o.vcol":
            assert v.rows("cat", out)[:3] == want
        shutil.rmtree(v.path(out)) if os.path.isdir(v.path(out)) else os.remove(v.path(out))
        sealed = [a if a != "safe.vcol" else "p.sealed" for a in args]
        r = subprocess.run([*WRAP, VCOL, *sealed, "--secret-file", "t.secret"], cwd=v.dir, capture_output=True)
        assert r.returncode not in (OK, USAGE) and not os.path.exists(v.path(out)), (args, r.returncode, r.stderr)
        v(*sealed, "--secret-file", "s.secret")
        if out == "o.vcol":
            assert v.rows("cat", out)[:3] == want
        shutil.rmtree(v.path(out)) if os.path.isdir(v.path(out)) else os.remove(v.path(out))
    v("verify", "safe.vcol", "--key", "wrong.pub", code=USAGE)
    # 2. a dump holds what was asked for, and nothing else
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE p (id int primary key, name text not null, price float check (price > 0)); INSERT INTO p VALUES (1,'Ann',9.5),(2,'Bob-secret',12.25),(3,'Cy-secret',100); CREATE TABLE other (x int); INSERT INTO other VALUES (77)")
    v("set", "s.vcol", "-t", "p", "name=New", "-w", "id = 1", "--keep")
    for kind in "postgres", "mysql", "sqlite", "mongo", "redis":
        for src, t in ("p.vcol", []), ("s.vcol", ["-t", "p"]), ("s.vcol", ["-t", "main.p"]):
            v("export", src, "d", "--to", kind, *t, "-w", "id = 1", "-c", "id,price")
            text = b"".join(open(os.path.join(w, f), "rb").read() for w, _, fs in os.walk(v.path("d")) for f in fs) if kind == "mongo" else open(v.path("d"), "rb").read()
            assert b"secret" not in text and b"Ann" not in text and b"New" not in text and b"9.5" in text or kind == "mongo" and b"secret" not in text and b"New" not in text, (kind, src)
            shutil.rmtree(v.path("d")) if kind == "mongo" else os.remove(v.path("d"))
        v("export", "s.vcol", "d", "--to", kind, "-t", "p", "--at", "1", "-n", "2")
        text = b"".join(open(os.path.join(w, f), "rb").read() for w, _, fs in os.walk(v.path("d")) for f in fs) if kind == "mongo" else open(v.path("d"), "rb").read()
        assert b"Ann" in text and b"Bob" in text and b"Cy" not in text and b"New" not in text, kind
        v("export", "s.vcol", "d", "--to", kind, "-t", "p", code=DATA)
        v("export", "s.vcol", "d", "--to", kind, "-t", "p", "--force", code=DATA if kind == "mongo" else OK)
        shutil.rmtree(v.path("d")) if kind == "mongo" else os.remove(v.path("d"))
    v("export", "s.vcol", "d.sql", "--to", "sqlite", "-t", "p", "-w", "id < 3")
    assert "PRIMARY KEY" in open(v.path("d.sql")).read().upper(), "the key goes along"
    v("import", "d.sql", "back.vcol")
    assert [r["id"] for r in v.rows("cat", "back.vcol")] == [1, 2]
    v("export", "s.vcol", "e", "--to", "postgres", "-w", "id = 1", code=USAGE)
    v("export", "s.vcol", "e", "--to", "postgres", "-t", "nix", code=NOTFOUND)
    v("export", "s.vcol", "e", "--to", "postgres", "-t", "nix", "-w", "id = 1", code=NOTFOUND)
    v("export", "s.vcol", "e", "--to", "postgres", "-t", "p", "-w", "nix = 1", code=DATA)
    v("export", "s.vcol", "e", "--to", "postgres", "--db", "nix", code=NOTFOUND)
    v("export", "p.vcol", "e", "--to", "postgres", "--escape", code=USAGE)
    v("export", "p.vcol", "e.csv", "--row", "1", code=USAGE)
    v("export", "p.vcol", "e.vcol", "-n", "2")
    assert len(v.rows("cat", "e.vcol")) == 2
    assert not [x for x in os.listdir(v.dir) if x == "e" or "stage" in x], os.listdir(v.dir)
    # 3. verify looks at the database that is named
    v("db", "s.vcol", "create", "two")
    v("import", "p.csv", "s.vcol", "-t", "two.q")
    for ok in ["--db", "two"], ["--db", "main"], ["--db", "two", "-t", "q"], ["-t", "two.q"], ["-t", "p"]:
        v("verify", "s.vcol", *ok)
    v("verify", "s.vcol", "--db", "nix", code=NOTFOUND)
    v("verify", "s.vcol", "--db", "two", "-t", "p", code=NOTFOUND)
    v("verify", "p.vcol", "--db", "main", code=USAGE)
    # 4. and 5. keys: the database, and commands that mean nothing alone
    v("key", "--db", "3", "s.vcol", "SET", "a", "drei")
    assert v("key", "--db", "db3", "s.vcol", "GET", "a") == "drei\n" and v("key", "--db", "0", "s.vcol", "EXISTS", "a") == "0\n" and v("key", "s.vcol", data="SELECT 3\nGET a\n").split() == ["OK", "drei"]
    v("key", "--db", "shop", "s.vcol", "GET", "a", code=USAGE)
    v("key", "--keep", "--label", "why", "s.vcol", "SET", "a", "vier")
    v("key", "--db", "3", "--keep", "--label", "why", "s.vcol", "SET", "a", "vier")
    assert [r["label"] for r in v.rows("log", "s.vcol", "-t", "db3.keys")] == ["why"]
    v("key", "--label", "why", "s.vcol", "SET", "a", "vier", code=USAGE)
    for w in ["VCOL.KEEP"], ["SUBSCRIBE", "c"], ["psubscribe", "c*"], ["MULTI"], ["SELECT", "3"]:
        v("key", "s.vcol", *w, code=USAGE)


def documents(v):
    """the short forms of document commands, and their answers as tables; views in ls and cat"""
    v("init", "s.vcol")
    one = lambda c, **k: json.loads(v("doc", "s.vcol", c, **k))
    many = lambda c, **k: [json.loads(x) for x in v("doc", "s.vcol", c, **k).splitlines()]
    r = many("db.p.bulkWrite([{insertOne: {document: {_id: 1, a: 'x', k: 1}}}, {insertOne: {document: {_id: 2, a: 'y,z'}}}, {updateOne: {filter: {_id: 1}, update: {$set: {a: 'q'}}}}, {replaceOne: {filter: {_id: 3}, replacement: {a: 'r'}, upsert: true}}, {updateMany: {filter: {}, update: {$inc: {n: 1}}}}, {deleteOne: {filter: {_id: 2}}}])")
    assert [x["n"] for x in r] == [1, 1, 1, 1, 3, 1], r
    assert many("db.p.find().sort({_id: 1})") == [{"_id": 1, "a": "q", "k": 1, "n": 1}, {"_id": 3, "a": "r", "n": 1}]
    v("doc", "s.vcol", "db.p.bulkWrite([{insertOne: {document: {_id: 1}}}, {insertOne: {document: {_id: 4}}}])", code=DATA)
    assert one("db.p.countDocuments({_id: 4})")["n"] == 0, "ordered: the first that fails ends it"
    v("doc", "s.vcol", "db.p.bulkWrite([{insertOne: {document: {_id: 1}}}, {insertOne: {document: {_id: 4}}}], {ordered: false})", code=DATA)
    assert one("db.p.countDocuments({_id: 4})")["n"] == 1
    for bad in "[]", "{}", "[{foo: {}}]", "[{insertOne: {}}]", "[{updateOne: {filter: {}}}]", "[{deleteMany: {}}]", "[{insertOne: {document: {}}, deleteOne: {filter: {}}}]":
        v("doc", "s.vcol", "db.p.bulkWrite(%s)" % bad, code=USAGE)
    assert one("db.p.findAndModify({query: {_id: 4}, update: {$set: {a: 'n'}}, new: true})")["value"] == {"_id": 4, "a": "n"}
    one("db.p.save({_id: 4, z: 1})")
    one("db.p.save({_id: 5, z: 2})")
    one("db.p.save({z: 3})")
    assert one("db.p.find({_id: 4})") == {"_id": 4, "z": 1} and one("db.p.find({z: {$gt: 0}}).count()")["n"] == 3 and one("db.p.find({z: {$gt: 0}}).skip(1).limit(1).size()")["n"] == 1
    one("db.p.update({z: {$gt: 1}}, {$set: {w: 1}})")
    assert one("db.p.find({w: 1}).count()")["n"] == 1
    one("db.p.update({z: {$gt: 1}}, {$set: {w: 1}}, {multi: true})")
    assert one("db.p.find({w: 1}).count()")["n"] == 2
    one("db.p.remove({w: 1}, true)")
    assert one("db.p.find({w: 1}).count()")["n"] == 1
    one("db.p.remove({w: 1}, {justOne: false}); ")
    assert one("db.p.find({w: 1}).count()")["n"] == 0
    one("db.p.createIndexes([{a: 1}, {k: -1}])")
    assert [i["name"] for i in many("db.p.getIndexes()")] == ["_id_", "a_1", "k_-1"]
    st = one("db.p.stats()")
    assert st["ns"] == "main.p" and st["count"] == one("db.p.countDocuments({})")["n"] and st["nindexes"] == 3 and st["size"] > 0, st
    one("db.p.dropIndexes()")
    assert [i["name"] for i in many("db.p.getIndexes()")] == ["_id_"]
    assert one("db.stats()")["collections"] == 1 and one("db.p.scopes()")["ok"] == 1
    v("doc", "s.vcol", "db.nix.stats()", code=NOTFOUND)
    assert one("db.p.aggregate([{$match: {_id: 1}}]).toArray()")["_id"] == 1 and one("db.p.find({_id: 1}).maxTimeMS(60000)")["_id"] == 1
    v("doc", "s.vcol", "db.p.find().maxTimeMS(-1)", code=USAGE)
    v("doc", "s.vcol", "db.p.find().explain()", code=USAGE)
    v("doc", "s.vcol", "db.big.insertMany([" + ",".join("{_id: %d}" % k for k in range(3000)) + "])")
    at = time.time()
    v("doc", "s.vcol", "db.big.aggregate([{$lookup: {from: 'big', pipeline: [{$match: {$expr: {$eq: ['$_id', -1]}}}], as: 'x'}}]).maxTimeMS(1)", code=BUSY)
    assert time.time() - at < (60 if WRAP else 10)
    v("set", "s.vcol", "-t", "p", 'doc={"_id": 1, "kept": 1}', "--row", "0", "--keep")
    assert many("db.p.versions()") and one("db.p.diffVersions(1)")["ok"] == 1
    one("db.p.restoreVersion(1)")
    # tables of documents
    v("doc", "s.vcol", "db.q.insertMany([{_id: 1, a: 'x,y'}, {_id: 2, b: [1, 2]}, {_id: 3, a: null, c: true}])")
    assert v("doc", "s.vcol", "db.q.find().sort({_id: 1})", "--csv").splitlines() == ["_id,a,b,c", '1,"x,y",,', '2,,"[1,2]",', "3,,,true"]
    assert "_id" in v("doc", "s.vcol", "db.q.find()", "--grid").splitlines()[0] and v("doc", "s.vcol", "{count: 'q'}", "--tsv").splitlines() == ["n\tok", "3\t1.0"]
    # views
    v("sql", "s.vcol", "CREATE TABLE t (id int, name text); INSERT INTO t VALUES (1,'a''b'),(2,'b'),(3,NULL),(4,'bcd'); CREATE VIEW w AS SELECT id, name FROM t WHERE id > 1; CREATE DATABASE two")
    assert [r["form"] for r in v.rows("ls", "s.vcol") if r["table"] == "w"] == ["view"]
    assert [r["id"] for r in v.rows("cat", "s.vcol", "-t", "w")] == [2, 3, 4] and v.rows("cat", "s.vcol", "-t", "main.w", "-c", "name", "-w", "id >= 2 and name ^= b") == [{"name": "b"}, {"name": "bcd"}]
    assert [r["id"] for r in v.rows("tail", "-2", "s.vcol", "-t", "w")] == [3, 4] and [r["id"] for r in v.rows("head", "-1", "s.vcol", "-t", "w", "--skip", "1")] == [3]
    assert [r["id"] for r in v.rows("cat", "s.vcol", "-t", "w", "-w", "name is null or id = 4")] == [3, 4] and v("cut", "s.vcol", "-t", "w", "-c", "id", "--csv").split() == ["id", "2", "3", "4"]
    v("cat", "s.vcol", "-t", "w", "--at", "1", code=USAGE)
    v("grep", "b", "s.vcol", "-t", "w", code=USAGE)
    v("cat", "s.vcol", "-t", "two.w", code=NOTFOUND)
    v("cat", "s.vcol", "-t", "nix", code=NOTFOUND)
    assert "pickle" in v("help", "import") and "gob" in v("help", "import")


def machines(v):
    """types for import, and what a state machine does next"""
    m = {"states": [{"id": "new", "start": True}, {"id": "waiting", "exit": "bye", "enter": "hi"}, {"id": "paid", "end": True}, {"id": "lost"}],
         "transitions": [{"source": "new", "target": "waiting", "event": "order"}, {"source": "waiting", "target": "paid", "event": "pay", "guard": "enough", "action": "book"},
                         {"source": "waiting", "goes": "previous", "event": "pay"}, {"source": "waiting", "target": "new", "on": "time", "after": 60 * 10**9}, {"source": "waiting", "target": "lost", "on": "value", "value": "gone"}],
         "events": [{"id": "order"}, {"id": "pay"}], "functions": [{"id": "enough", "for": "guard"}, {"id": "book", "for": "action"}, {"id": "hi", "for": "enter"}, {"id": "bye", "for": "exit"}]}
    v.write("m.jsonl", "".join(json.dumps(x) + "\n" for x in ({"id": 1, "d": "2.5", "t": "2024-01-02", "b": "true", "m": m}, {"id": 2, "d": "3", "t": None, "b": "false", "m": None})))
    v("import", "m.jsonl", "plain.vcol")                                 # texts that look like numbers, dates and truths are texts
    assert [r["type"] for r in v.rows("schema", "plain.vcol")] == ["i8", "text", "text", "text", "json"] and v.rows("cat", "plain.vcol", "-c", "d,t,b")[0] == {"d": "2.5", "t": "2024-01-02", "b": "true"}
    v("import", "m.jsonl", "m.vcol", "--types", "m=machine,d=decimal:2,t=date,b=bool")
    assert [r["type"] for r in v.rows("schema", "m.vcol")] == ["i8", "decimal(2)", "datetime(D)", "bool", "machine"]
    for bad, code in ("m=nix", USAGE), ("m", USAGE), ("nix=i8", DATA), ("m=i8", DATA), ("d=machine", DATA), ("d=i8,d=i4", USAGE):
        v("import", "m.jsonl", "bad.vcol", "--types", bad, code=code)
        assert not v.exists("bad.vcol")
    step = lambda *a, **k: [json.loads(x) for x in v("step", "m.vcol", *a, "--json", **k).splitlines()]
    assert step("--event", "order")[0] == {"guard": None, "state": "waiting", "previous": "new", "exit": None, "action": None, "enter": "hi", "stay": None}
    assert [(r["guard"], r["state"]) for r in step("waiting", "--event", "pay", "--previous", "new")] == [("enough", "paid"), (None, "new")]
    assert step("waiting", "--waited", "2m")[0]["state"] == "new" and step("waiting", "--value", "gone")[0]["state"] == "lost" and step("waiting", "--value", '"gone"')[0]["state"] == "lost"
    for none in ("waiting", "--waited", "59s"), ("paid", "--event", "pay"), ("new",), ("--row", "1"), ("waiting", "--value", "3"):
        assert step(*none, code=NONE) == []
    for bad in ("waiting", "--event", "pay", "--value", "1"), ("waiting", "--waited", "long"), ("--doubts", "--event", "pay"), ("--row", "x"):
        step(*bad, code=USAGE)
    step("waiting", "--event", "pay", code=USAGE)                         # no --previous
    step("nix", code=NOTFOUND); step("--event", "nix", code=NOTFOUND); step("--row", "2", code=USAGE); step("-c", "id", code=DATA)
    v("step", "plain.vcol", code=DATA)
    assert step("--doubts") == []
    m["transitions"].pop()
    v("set", "m.vcol", "m=" + json.dumps(m), "--row", "0", "--keep")          # the machine of a change
    assert step("waiting", "--value", "gone", code=NONE) == [] and [r["name"] for r in step("--doubts", code=NONE)] == ["lost"]
    assert step("waiting", "--value", "gone", "--at", "1")[0]["state"] == "lost"


def replicas(v):
    """a copy that follows, is read, refuses changes and takes over"""
    v("init", "one.vcol")
    v("sql", "one.vcol", "CREATE TABLE t (id int primary key); INSERT INTO t VALUES (1)")
    v("replica", "one.vcol", code=NONE)
    v("replica", "one.vcol", "init", "one")
    v("replica", "one.vcol", "nix", code=USAGE); v("replica", "one.vcol", "serve", code=USAGE); v("replica", "nix.vcol", code=NOTFOUND)
    sock = os.path.join(v.dir, "s")
    where = lambda f: json.loads(v("replica", f))
    ids = lambda f: [r["id"] for r in v.rows("cat", f, "-t", "t")]
    go = lambda *a: subprocess.Popen(WRAP + [VCOL, *a], cwd=v.dir, stderr=subprocess.PIPE, stdout=subprocess.PIPE)
    run = [go("replica", "one.vcol", "serve", sock), go("replica", "two.vcol", "follow", "two", sock)]
    try:
        def level():
            p = where("one.vcol")
            end = time.time() + 60
            while not v.exists("two.vcol.repl") and time.time() < end: time.sleep(0.05)
            v("replica", "two.vcol", "wait", "%d.%d.%d" % (p["term"], p["generation"], p["transaction"]), "--seconds", "60")
        level()
        assert ids("two.vcol") == [1]
        for k in 2, 3, 4: v("sql", "one.vcol", "INSERT INTO t VALUES (%d)" % k)
        level()
        assert ids("two.vcol") == [1, 2, 3, 4] and where("two.vcol")["role"] == "replica" and where("one.vcol")["role"] == "primary"
        v("sql", "two.vcol", "INSERT INTO t VALUES (9)", code=PERM)
        v("replica", "two.vcol", "wait", "1.999999.0", "--seconds", "0", code=BUSY)
        v("replica", "two.vcol", "wait", "1.2", code=USAGE)
        v("replica", "none.vcol", "wait", "1.2.0", "--seconds", "60", code=4)
        shutil.copy(v.path("two.vcol.repl"), v.path("late.vcol.repl"))
        v("replica", "late.vcol", "wait", "1.2.0", "--seconds", "0", code=BUSY)
        v("replica", "one.vcol", "serve", os.path.join(v.dir, "s2"), code=BUSY)
    finally:
        for p in run: p.send_signal(signal.SIGTERM)                  # on Windows this ends it at once
        out = [p.communicate(timeout=60)[1].decode() for p in run]
    assert WINDOWS or [p.returncode for p in run] == [0, 0] and "replica 1 has come" in out[0] and "connected" in out[1] and not v.exists("s"), out
    v("replica", "two.vcol", "promote", code=USAGE)
    v("replica", "two.vcol", "promote", "--yes")
    v("sql", "two.vcol", "INSERT INTO t VALUES (5)")
    assert ids("two.vcol") == [1, 2, 3, 4, 5] and where("two.vcol")["term"] == 2
    v("replica", "one.vcol", "leave", "--yes")
    v("replica", "one.vcol", code=NONE)
    v("verify", "one.vcol", "two.vcol")


def trees_graphs(v):
    """files of other programs with trees and graphs, there and back"""
    v.write("g.graphml", '<graphml xmlns="http://graphml.graphdrawing.org/xmlns"><key id="w" for="edge" attr.name="w" attr.type="double"/><graph id="G" edgedefault="directed"><node id="a"/><node id="b"/><edge source="a" target="b"><data key="w">1.5</data></edge></graph></graphml>')
    v("import", "g.graphml", "g.vcol")
    want = v.rows("cat", "g.vcol")
    assert want[0]["about"] == {"id": "G"} or json.loads(want[0]["about"]) == {"id": "G"}
    for to in "graphml", "node-link":
        v("export", "g.vcol", "h." + to, "--to", to)
        v("import", "h." + to, "h_%s.vcol" % to, "--from", to)
        assert v.rows("cat", "h_%s.vcol" % to, "-c", "graph") == v.rows("cat", "g.vcol", "-c", "graph"), to
    assert v("export", "g.vcol", "--to", "edges").splitlines() == ["source,target,w", "a,b,1.5"]
    assert v("export", "g.vcol", "g.dot").strip() == "" and "->" in open(os.path.join(v.dir, "g.dot")).read()
    assert v("export", "g.vcol", "--to", "mtx", "--names", "weight=w").splitlines()[1:] == ["2 2 1", "1 2 1.5"]
    v("export", "g.vcol", "--to", "newick", code=DATA)
    v("export", "g.vcol", "--to", "mtx", "--strict", code=DATA)
    v("append", "g.vcol", "g.graphml")
    assert len(v.rows("cat", "g.vcol")) == 2
    v("export", "g.vcol", "--to", "mtx", code=DATA)
    assert v("export", "g.vcol", "--to", "nodes", "--row", "1").split() == ["id", "a", "b"]
    v.write("e.csv", "from,to,w\n1,2,0.5\n2,3,1\n")
    v.write("n.csv", "id,kind,name\n1,x,Ann\n2,y,Bob\n3,x,Cy\n")
    v("import", "e.csv", "e.vcol", "--from", "edges", "--names", "source=from,target=to", "--nodes", "n.csv", "--undirected")
    assert v("export", "e.vcol", "--to", "nodes").splitlines() == ["id,kind,name", "1,x,Ann", "2,y,Bob", "3,x,Cy"]
    v("import", "e.csv", "f.vcol", "--from", "edges", code=DATA)
    v("import", "e.csv", "f.vcol", "--from", "edges", "--names", "what=x", code=USAGE)
    v.write("t.nwk", "(a:1,b:2)c;\n(d,e);\n")
    v("import", "t.nwk", "t.vcol")
    assert v("export", "t.vcol", "--to", "newick").splitlines() == ["(a:1.0,b:2.0)c;", "(d,e);"]
    assert v("export", "t.vcol", "--to", "newick", "--row", "1").splitlines() == ["(d,e);"]
    v.write("bad.graphml", '<!DOCTYPE g [<!ENTITY x SYSTEM "file:///etc/passwd">]><graphml>&x;</graphml>')
    v("import", "bad.graphml", "bad.vcol", code=DATA)
    assert not os.path.exists(os.path.join(v.dir, "bad.vcol"))


def safety(v):
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    fp = v("keygen", "me").strip()
    v("keygen", "me", "--secret")
    v.write("pw", "secret\n")
    v("keygen", "pw1", "--password-file", "pw")
    v("sign", "p.vcol", "-k", "pw1.key", code=FAIL)
    v("sign", "p.vcol", "-k", "pw1.key", "--password-file", "pw")
    v("check", "p.vcol", "-k", "me.pub", code=CORRUPT)
    v("check", "p.vcol", "-k", "pw1.pub")
    v("cp", "p.vcol", "safe.vcol", "--safe", "--hashes")
    assert len(v.rows("cat", "safe.vcol", "--untrusted")) == 4
    v("cat", "safe.vcol", "--untrusted", "--key", "me.pub", code=NOTFOUND)
    assert v("sign", "safe.vcol", "-k", "me.key", "--inside", "--name", "safe.vcol", "--version", "3").strip() == fp
    assert v("check", "safe.vcol", "-k", "me.pub", "--inside", "--version", "3").strip() == fp
    v("check", "safe.vcol", "-k", "me.pub", "--inside", "--version", "4", code=CORRUPT)
    assert len(v.rows("cat", "safe.vcol", "--untrusted", "--key", "me.pub")) == 4
    v("cat", "safe.vcol", code=CORRUPT)
    v("cat", "p.vcol", "--untrusted", code=CORRUPT if False else FAIL)
    v("seal", "p.vcol", "x.vcolx", "--secret-file", "me.secret")
    v("seal", "p.vcol", "x.vcolx", "--secret-file", "me.secret", code=DATA)
    assert v.rows("file", "x.vcolx")[0]["kind"] == "vcol: encrypted" and len(v.rows("cat", "x.vcolx", "--secret-file", "me.secret")) == 4
    v("cat", "x.vcolx", code=CORRUPT)
    v("unseal", "x.vcolx", "back.vcol", "--secret-file", "me.secret")
    assert open(v.path("back.vcol"), "rb").read() == open(v.path("p.vcol"), "rb").read()
    v("sum", "p.vcol", "-o", "sums")
    v("sum", "--check", "sums")
    v("repair", "p.vcol", "--protect", "10")
    v("repair", "p.vcol")
    v("sum", "--check", "sums", code=NONE)
    b = bytearray(open(v.path("p.vcol"), "rb").read())
    b[300:304] = b"ZZZZ"
    v.write("p.vcol", bytes(b))
    v("verify", "p.vcol", code=CORRUPT)
    v("repair", "p.vcol", code=NONE)
    v("repair", "p.vcol", "--fix", code=USAGE)
    v("repair", "p.vcol", "--fix", "--backup", "p.bak")
    v("verify", "p.vcol")
    env = {"VCOL_AUDIT": v.path("trail.jsonl"), "VCOL_AUDIT_KEY": v.path("me.key")}
    v("init", "s.vcol", env=env)
    v("sql", "s.vcol", "CREATE TABLE c (id int); INSERT INTO c VALUES (1)", env=env)
    assert any(r["what"] == "signed marks" and int(r["value"]) >= 1 for r in v.rows("audit", "verify", "trail.jsonl", "--key", "me.pub"))
    t = open(v.path("trail.jsonl"), encoding="utf-8").read()
    v.write("trail.jsonl", t.replace("s.vcol", "t.vcol", 1))
    v("audit", "verify", "trail.jsonl", "--key", "me.pub", code=CORRUPT)
    v("wc", "back.vcol", env={"VCOL_LOG": "trace", "VCOL_LOG_DIR": v.path("logs")})
    logs = [x for x in os.listdir(v.path("logs")) if x.endswith(".log")]
    assert logs and os.path.getsize(os.path.join(v.path("logs"), logs[0])), logs


def rescue(v):
    """old values, unfinished writes, changes taken back, values kept for some days"""
    v.write("p.csv", CSV)
    v("import", "p.csv", "p.vcol")
    v("append", "p.vcol", "p.csv")
    good = open(v.path("p.vcol"), "rb").read()
    v("append", "p.vcol", "p.csv")
    more = open(v.path("p.vcol"), "rb").read()
    assert more[: len(good)] == good and len(v.rows("cat", "p.vcol")) == 12
    v("repair", "p.vcol", "--rescue", code=NONE)
    # a program was killed while it wrote
    v.write("p.vcol", more[:-40])
    v("repair", "p.vcol", code=NONE)
    assert "--fix" in v.err
    v("repair", "p.vcol", "--fix", "-y")
    assert "--rescue" in v.err and open(v.path("p.vcol"), "rb").read() == good
    r = v.rows("repair", "p.vcol", "--rescue")
    assert len(r) == 1 and int(r[0]["number"]) == 1 and int(r[0]["rows"]) == 4 and r[0]["what"] == "rows", r
    v("repair", "p.vcol", "--rescue", "--add", "2", code=NOTFOUND)
    v("repair", "p.vcol", "--rescue", "--add", "1")
    assert [x["id"] for x in v.rows("cat", "p.vcol")] == [1, 2, 3, 4] * 3
    v("repair", "p.vcol", "--add", "1", code=USAGE)
    v("repair", "p.vcol", "--rescue", "--fix", code=USAGE)
    # the last change is taken back, while its old values are there
    v("append", "p.vcol", "p.csv")
    v("restore", "p.vcol", code=USAGE)
    v("restore", "p.vcol", "--undo", code=USAGE)
    v("restore", "p.vcol", "--undo", "-y")
    assert len(v.rows("cat", "p.vcol")) == 12
    v("rm", "p.vcol", "-w", "id = 2", "-y")
    v("restore", "p.vcol", "--undo", "-y", code=NOTFOUND)
    v("stat", "p.vcol")
    assert "still in its bytes" not in v.err
    # kept for some days
    v("set", "p.vcol", "price=1.5", "-w", "id = 1", "--keep-days", "5")
    log = v.rows("log", "p.vcol")
    assert len(log) == 1 and log[0]["until"] > log[0]["time"], log
    assert v.rows("cat", "p.vcol", "--at", "1")[0]["price"] == 9.5
    v("restore", "p.vcol", "1", "--keep")
    assert v.rows("cat", "p.vcol")[0]["price"] == 9.5 and v.rows("log", "p.vcol")[0]["until"] is None
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE c (id int, w int); INSERT INTO c VALUES (1, 5), (2, 6)")
    v("sql", "s.vcol", "UPDATE c SET w = 7 WHERE id = 1", "--keep-days", "3")
    assert v.rows("log", "s.vcol", "-t", "c")[0]["until"]
    v("key", "s.vcol", "SET a 1", "--keep-days", "3", code=USAGE)


def together(v):
    """several programs change one table at the same time: nothing is lost, nothing hangs"""
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE c (id int primary key, w int)")
    n, each = 4, 6

    def writer(w):
        for k in range(each):
            for _ in range(200):
                r = subprocess.run([*WRAP, VCOL, "sql", "s.vcol", "INSERT INTO c VALUES (%d, %d)" % (w * 100 + k, w)], cwd=v.dir, capture_output=True, timeout=600)
                if r.returncode != BUSY:
                    break
                time.sleep(0.01)
            assert r.returncode == OK, r.stderr

    def reader(_):
        for _ in range(each):
            r = subprocess.run([*WRAP, VCOL, "sql", "s.vcol", "SELECT count(*) FROM c"], cwd=v.dir, capture_output=True, timeout=600)
            assert r.returncode == OK, r.stderr

    with ThreadPoolExecutor(n + 1) as x:
        for f in [x.submit(writer, w) for w in range(n)] + [x.submit(reader, 0)]:
            f.result()
    assert v.rows("wc", "s.vcol")[0]["rows"] == n * each
    v("verify", "s.vcol")


def terminal(v):
    """the shell on a terminal: editing, history, Tab, Ctrl+C"""
    if WINDOWS:
        return
    import pty, select, signal
    v("init", "s.vcol")
    v("sql", "s.vcol", "CREATE TABLE parcels (id int, state text); INSERT INTO parcels VALUES (1, 'new')")
    pid, fd = pty.fork()
    if not pid:
        os.chdir(v.dir)
        os.environ["TERM"] = "xterm"
        cmd = [*WRAP, VCOL, "shell", "s.vcol", "--history", "hist"]
        os.execvp(cmd[0], cmd)
    seen = b""

    def until(text, limit=60):
        nonlocal seen
        end = time.time() + limit
        while text not in seen:
            assert time.time() < end, (text, seen[-600:])
            if select.select([fd], [], [], 0.2)[0]:
                try:
                    seen += os.read(fd, 65536)
                except OSError:
                    break
        assert text in seen, (text, seen[-600:])
        seen = seen[seen.index(text) + len(text):]

    prompt = b"\x1b[?2004h\rmain sql> "  # a new line; every key draws the words again
    until(prompt)
    os.write(fd, b"SELECT * FROM parc\t")
    until(b"parcels")
    os.write(fd, b" WHERE sta\t")
    until(b"state")
    os.write(fd, b" = 'new'\x01\x05;\r")
    until(b"new")
    until(prompt)
    os.write(fd, "SELECT 'xü'\x7f\x7fy';\r".encode())
    until(b"xy")
    until(prompt)
    os.write(fd, b"\x1b[A\x1b[A\r")  # the first command again
    until(b"new")
    until(prompt)
    os.write(fd, b"SELECT\r")
    until(b"main sql. ")
    os.write(fd, b"\x03")
    until(b"^C")
    until(prompt)
    os.write(fd, b"SELECT count(*) + 40 AS a FROM parcels;\rSELECT 7 * 11 AS b;\rSELECT 7 * 13 AS c;\r")  # typed ahead: nothing is lost
    until(b"77")
    until(b"91")
    until(prompt)
    os.write(fd, b"WITH RECURSIVE t(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM t WHERE n < 100000000) SELECT count(*) FROM t;\r")
    time.sleep(3 if WRAP else 0.7)
    os.write(fd, b"\x03")
    until(prompt)
    os.write(fd, b"\\q\r")
    end = time.time() + 60
    while time.time() < end:
        p, st = os.waitpid(pid, os.WNOHANG)
        if p:
            break
        if select.select([fd], [], [], 0.1)[0]:
            try:
                os.read(fd, 65536)
            except OSError:
                pass
    else:
        os.kill(pid, signal.SIGKILL)
        raise AssertionError("the shell does not end")
    assert os.WIFEXITED(st) and os.WEXITSTATUS(st) == 0, st
    h = open(v.path("hist"), encoding="utf-8").read()
    assert "SELECT * FROM parcels WHERE state = 'new';" in h, h
    assert os.stat(v.path("hist")).st_mode & 0o777 == 0o600


def work(v):
    """many tasks at once, by the workers of the library"""
    v.write("w.csv", CSV)
    v("import", "w.csv", "w.vcol")
    lines = [{"op": "append", "path": "w.vcol", "from": "w.csv"} for _ in range(8)] + [{"op": "compact", "path": "w.vcol"}, {"op": "copy", "path": "w.csv", "to": "x.csv"}]
    v.write("tasks", "# a remark\n\n" + "".join(json.dumps(x) + "\n" for x in lines))
    out = [json.loads(x) for x in v("work", "tasks", "--jobs", "4").splitlines()]
    assert sorted(x["task"] for x in out) == list(range(1, 11)) and all(x["ok"] for x in out), out
    assert [x["task"] for x in out if x["op"] in ("append", "compact")] == list(range(1, 10)), "changes of one file in their order"
    assert len(v.rows("cat", "w.vcol")) == 36
    v.write("tasks", json.dumps({"op": "read", "path": "w.vcol", "columns": ["id"], "start": 2, "count": 3, "order": "stack"}) + "\n" + json.dumps({"op": "count", "path": "w.vcol", "priority": 7}))
    out = {x["op"]: x for x in map(json.loads, v("work", "tasks").splitlines())}
    assert out["read"]["result"] == {"rows": 36, "data": [{"id": 3}, {"id": 4}, {"id": 1}]} and out["count"]["result"] == 36, out
    v.write("tasks", 'no task\n{"op":"nothing"}\n{"op":"count","path":"w.vcol"}\n')
    out = [json.loads(x) for x in v("work", "tasks", code=USAGE).splitlines()]
    assert [x["ok"] for x in out] == [True] and "line 1" in v.err and "line 2" in v.err, (out, v.err)
    v.write("tasks", '{"op":"count","path":"none.vcol"}\n')
    out = json.loads(v("work", "tasks", code=NOTFOUND))
    assert not out["ok"] and out["name"] and "none.vcol" in out["error"], out
    state = json.loads(v("work", "--state"))
    assert -1 <= state["card_use"] <= 100, state
    may = state["may"]
    assert may["calculate"] >= 2 and may["wait"] >= 4 and may["bytes"] >= 16 << 20, may


def archive(v):
    """a folder as one file"""
    src = v.path("docs")
    os.makedirs(os.path.join(src, "notes", "old"))
    text = "".join("line %d of the plan\n" % k for k in range(3000)).encode()
    files = {"plan.md": text, "notes/a.md": b"alpha\nBeta\n", "notes/old/b.bin": bytes(range(256)) * 40, "empty": b"", "same.md": text}
    for name, data in files.items():
        with open(os.path.join(src, *name.split("/")), "wb") as f:
            f.write(data)

    def bytes_of(folder):
        out = {}
        for root, _, names in os.walk(folder):
            for n in names:
                p = os.path.join(root, n)
                out[os.path.relpath(p, folder).replace(os.sep, "/")] = open(p, "rb").read()
        return out

    v("archive", "d.vcol", "pack", "docs")
    v("archive", "d.vcol", "pack", "docs", code=DATA)  # it is there already
    assert os.path.getsize(v.path("d.vcol")) < sum(map(len, files.values()))
    assert {r["path"] for r in v.rows("archive", "d.vcol", "list") if r["kind"] == "file"} == set(files)
    assert {r["path"] for r in v.rows("ls", "d.vcol")} == {"plan.md", "same.md", "empty", "notes"}
    assert "archive" in v("file", "d.vcol")
    v("verify", "d.vcol")
    v("archive", "d.vcol", "test")
    v("archive", "d.vcol", "unpack", "out")
    assert bytes_of(v.path("out")) == files
    v("archive", "d.vcol", "unpack", "out", code=DATA)  # nothing is replaced
    v("archive", "d.vcol", "unpack", "out", "--force")
    v("archive", "d.vcol", "unpack", "some", "notes/old")
    assert set(bytes_of(v.path("some"))) == {"notes/old/b.bin"}
    assert v("archive", "d.vcol", "cat", "notes/a.md").replace("\r", "") == "alpha\nBeta\n"
    assert {r["path"] for r in v.rows("archive", "d.vcol", "find", "**/*.md")} >= {"notes/a.md"}
    v("archive", "d.vcol", "find", "*.zip", code=NONE)
    hits = v.rows("archive", "d.vcol", "grep", "-i", "beta")
    assert [(r["path"], r["line"], r["text"]) for r in hits] == [("notes/a.md", 2, "Beta")], hits
    v.write("new.md", "a new text\n")
    v("archive", "d.vcol", "put", "new.md", "notes/new.md")
    v("archive", "d.vcol", "mv", "notes/new.md", "new.md")
    assert v("archive", "d.vcol", "cat", "new.md").strip() == "a new text"
    v("archive", "d.vcol", "rm", "new.md", code=USAGE)
    v("archive", "d.vcol", "rm", "new.md", "notes", "--yes")
    v("archive", "d.vcol", "cat", "new.md", code=NOTFOUND)
    v("archive", "d.vcol", "clean")
    v("archive", "d.vcol", "repack")
    v("archive", "d.vcol", "repack", "e.vcol")
    info = {r["what"]: r["value"] for r in v.rows("archive", "e.vcol", "info")}
    assert info["files"] == 3 and info["bytes"] == 2 * len(text), info
    v("archive", "d.vcol", "nix", code=USAGE)
    v("archive", "none.vcol", code=NOTFOUND)
    lines = [{"op": "archive", "do": "list", "path": "d.vcol", "depth": 1}, {"op": "archive", "do": "put", "path": "d.vcol", "name": "x/y.md", "text": "from a task"}]
    v.write("tasks", "".join(json.dumps(x) + "\n" for x in lines))
    out = [json.loads(x) for x in v("work", "tasks").splitlines()]
    assert len(out) == 2 and all(x["ok"] for x in out), out
    v.write("tasks", json.dumps({"op": "archive", "do": "read", "path": "d.vcol", "name": "x/y.md"}) + "\n")
    assert json.loads(v("work", "tasks"))["result"] == {"bytes": 11, "text": "from a task"}


def main():
    base = tempfile.mkdtemp(prefix="vcol_cli_")
    only = os.environ.get("ONLY", "").split()
    tests = [t for t in (usage, look, change, database, queries, convert, options, documents, machines, replicas, trees_graphs, safety, rescue, together, work, archive, terminal) if not only or t.__name__ in only]
    bad = 0

    def one(t):
        at = time.time()
        try:
            t(T(base, t.__name__))
            return "  PASS  %s (%.1f s)" % (t.__name__, time.time() - at), 0
        except BaseException as e:
            import traceback
            where = [f for f in traceback.extract_tb(e.__traceback__) if f.filename == __file__ or f.filename.endswith("cli.py")]
            return "FAIL  %s, line %s: %s: %s" % (t.__name__, ",".join(str(f.lineno) for f in where), type(e).__name__, e), 1

    with ThreadPoolExecutor(int(os.environ.get("JOBS", "3"))) as x:
        rest = [t for t in tests if t is not terminal]
        for text, b in x.map(one, rest):
            print(text, flush=True)
            bad += b
    if terminal in tests:  # it forks: alone
        text, b = one(terminal)
        print(text)
        bad += b
    if bad:
        print("the files are in", base)
    else:
        shutil.rmtree(base)
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
