"""Functions of add-ons in SQL, formulas and by hand (addon-functions.md), libraries in other languages (addon-libraries.md), LibreOffice and ffmpeg in formulas (addon-office-ffmpeg.md).
    python3 addon_functions.py VCOL EXAMPLES [TEST ..]     EXAMPLES: the folder with the built example `shop`
A language or a program that is not on this computer is left out, and said so."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

VCOL, EXAMPLES = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
MAC = sys.platform == "darwin"                                     # there g++ and gcc are other names of clang
CC, CPP = ("clang", "clang++") if MAC else ("gcc", "g++")
SKIPPED = []


class Home:
    def __init__(self, base, name):
        self.dir = os.path.join(base, name)
        os.makedirs(self.dir + "/cfg")
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("VCOL") and k not in ("DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR")}
        self.env.update(HOME=self.dir, XDG_CONFIG_HOME=self.dir + "/cfg", SECRET_OF_THE_USER="1", TMPDIR=self.dir)

    def __call__(self, *args, code=0, timeout=120):
        r = subprocess.run([VCOL, *args], cwd=self.dir, env=self.env, capture_output=True, timeout=timeout)
        self.out, self.err = r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")
        assert code is None or r.returncode == code, "vcol %s: ended with %d, not %s\n%s\n%s" % (" ".join(args)[:300], r.returncode, code, self.out[-2000:], self.err[-2000:])
        return self.out

    def write(self, name, b):
        p = os.path.join(self.dir, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(b if isinstance(b, bytes) else b.encode())
        return p

    def table(self, rows):
        """t(id, net, name) with these rows; a net of None is a blank"""
        if os.path.exists(self.dir + "/s.vcol"):
            os.remove(self.dir + "/s.vcol")
        self("init", "s.vcol")
        vals = ",".join("(%d, %s, %s)" % (k, "NULL" if n is None else repr(float(n)), "'n%d'" % k) for k, n in enumerate(rows))
        self.write("i.sql", "CREATE TABLE t (id int primary key, net float, name text); " + ("INSERT INTO t VALUES " + vals if rows else ""))
        self("sql", "s.vcol", "-f", "i.sql")

    def sql(self, text, code=0):
        self.write("q.sql", text)
        self("sql", "s.vcol", "-f", "q.sql", "--json", code=code)
        if code != 0:
            return self.out + self.err
        return [json.loads(l) for l in self.out.splitlines() if l.strip()]

    def try_(self, name, *words, code=0):
        self("addon", "try", name, "--", *words, code=code)
        return json.loads(self.out) if code == 0 else self.out + self.err


def rows_of(res):
    """the rows of the first answer of --json, as lists"""
    first = res[0]
    v = list(first.values())[0] if isinstance(first, dict) and len(first) == 1 else first
    return v


# ---------------------------------------------------------------- shop, an add-on with functions (examples/shop.rs)
def shop(h):
    h("addon", "add", os.path.join(EXAMPLES, "shop"), "--yes")


def by_hand(h):
    shop(h)
    h("addon", "functions", "--json")
    names = {json.loads(l)["name"] for l in h.out.splitlines() if l.strip()}
    assert {"SHOP.PRICE", "SHOP.LABEL", "SHOP.TOTAL", "SHOP.WRONG"} <= names, names
    r = h.try_("SHOP.PRICE", "100")
    assert abs(r["result"] - 120.0) < 1e-9, r
    r = h.try_("SHOP.PRICE", "100", "0.5")
    assert abs(r["result"] - 150.0) < 1e-9, r
    r = h.try_("SHOP.PRICE", "-1")
    assert "error" in r and "below 0" in r["error"], r
    h("addon", "try", "SHOP.NOSUCH", "1", code=None)
    assert "no function" in h.out + h.err, h.out + h.err
    r = h.try_("SHOP.LABEL", "Grüße")
    assert isinstance(r["result"], str) and r["result"], r


def in_sql(h):
    shop(h)
    for n in (1, 255, 256, 257, 8192, 8193):
        h.table([k % 7 for k in range(n)])
        out = h.sql("SELECT id, shop.price(net) AS p FROM t ORDER BY id")
        got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
        assert len(got) == n, (n, len(got), str(out)[:300])
        for k, r in enumerate(got):
            p = r["p"] if isinstance(r, dict) else r[1]
            assert abs(p - (k % 7) * 1.2) < 1e-9, (n, k, r)


def blanks_and_errors(h):
    shop(h)
    h.table([10, None, 20])
    out = h.sql("SELECT id, shop.price(net, 1) AS p FROM t ORDER BY id")
    got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
    ps = [r["p"] if isinstance(r, dict) else r[1] for r in got]
    assert ps == [20, None, 40], ps
    h.table([10, -5, 20])                                             # a row that fails ends the query in SQL (addon-functions.md section 7)
    out = h.sql("SELECT id, shop.price(net) AS p FROM t ORDER BY id", code=8)
    assert "below 0" in out, out


def where_and_limit(h):
    shop(h)
    h.table(list(range(20)))
    out = h.sql("SELECT id FROM t WHERE shop.price(net) > 12 ORDER BY id LIMIT 3")
    got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
    ids = [r["id"] if isinstance(r, dict) else r[0] for r in got]
    assert ids == [11, 12, 13], ids


def wrong_answers(h):
    shop(h)
    h.table([1, 1, 1])
    for how, word in ((1, "rows"), (2, "description says"), (5, "worked out"), (4, "ended")):
        h.table([how] * 3)
        out = h.sql("SELECT shop.wrong(net) FROM t", code=None)
        text = json.dumps(out) + h.err + h.out
        assert word in text, (how, text[:600])


def hanging(h):
    shop(h)
    h.table([3])
    t = time.time()
    h.sql("SELECT shop.wrong(net) FROM t", code=None)
    assert time.time() - t < 60, "a silent add-on held the query for %.0f s" % (time.time() - t)
    assert "silent" in h.err + h.out, h.err + h.out


def missing(h):
    h.table([1])
    out = h.sql("SELECT shop.price(net) FROM t", code=None)
    assert "shop" in out and "not switched on" in out, out
    shop(h)
    h("addon", "off", "shop")
    out = h.sql("SELECT shop.price(net) FROM t", code=None)
    assert "not switched on" in out, out


def never_code(h):
    """an add-on whose name looks like program code may not have functions (patent rules)"""
    shop(h)
    h.table([1])
    for name in ("python.run", "eval.x", "exec.y", "script.z"):
        out = h.sql("SELECT %s(net) FROM t" % name, code=None)
        assert "not switched on" in out or "no function" in out or "not" in out, out


FORMULA = r"""
import ctypes, json, os, sys
class Buf(ctypes.Structure):
    _fields_ = [("p", ctypes.POINTER(ctypes.c_uint8)), ("n", ctypes.c_uint64), ("cap", ctypes.c_uint64)]
lib = ctypes.CDLL(sys.argv[1])
def ask(o):
    q = json.dumps(o).encode(); b = Buf(); err = ctypes.create_string_buffer(1024)
    rc = lib.vcol_blocks(q, ctypes.c_uint64(len(q)), ctypes.byref(b), err, ctypes.c_size_t(1024))
    return rc, ctypes.string_at(b.p, b.n).decode() if b.n else "", err.value.decode()
rc, out, err = ask({"do": "catalog"})
assert rc == 0 and "SHOP.PRICE" in out and "\"addons\"" in out, (rc, out[:300], err)
rc, out, err = ask({"do": "run", "path": sys.argv[2], "table": "t", "steps": [{"do": "formula", "name": "w", "formula": "=SHOP.PRICE([net], 0.5)"}, {"do": "select", "columns": ["w"]}]})
assert rc == 0 and '"rows":[[15],[30]]' in out.replace(" ", ""), (rc, out[:400], err)
rc, out, err = ask({"do": "run", "path": sys.argv[2], "table": "t", "steps": [{"do": "formula", "name": "w", "formula": "=SHOP.TOTAL([net])"}]})
assert rc != 0 and "not possible in formulas yet" in err, (rc, out[:300], err)
rc, out, err = ask({"do": "run", "path": sys.argv[2], "table": "t", "steps": [{"do": "formula", "name": "w", "formula": "=NOSUCH.PRICE([net])"}]})
assert rc != 0, (rc, out[:300], err)
print("formulas ok")
"""


def formulas(h):
    lib = os.path.join(os.path.dirname(VCOL), "lib", "libvcol.so")
    if not os.path.exists(lib):
        return SKIPPED.append("formulas: no lib/libvcol.so beside the program (make lib)")
    shop(h)
    h("init", "f.vcol")
    h.write("f.sql", "CREATE TABLE t (id int primary key, net float); INSERT INTO t VALUES (1, 10), (2, 20)")
    h("sql", "f.vcol", "-f", "f.sql")
    r = subprocess.run([sys.executable, "-I", "-c", FORMULA, lib, h.dir + "/f.vcol"], cwd=h.dir, env=dict(h.env, VCOL_BOX=VCOL), capture_output=True, timeout=120)
    assert r.returncode == 0 and b"formulas ok" in r.stdout, (r.stdout.decode()[-1500:], r.stderr.decode()[-1500:])


# ---------------------------------------------------------------- libraries in other languages
def have(p):
    return shutil.which(p) is not None


def attach(h, lang, path, *more, code=0):
    return h("addon", "attach", "pricing", lang, path, "--yes", *more, code=code)


PY = '''
def net(gross: float, rate: float = 0.2) -> float:
    """the price without tax"""
    if gross < 0:
        raise ValueError("below zero")
    return gross / (1 + rate)

def shout(s: str) -> str:
    return s.upper()

def untyped(a, b):
    return a
'''


def python(h):
    if not have("python3"):
        return SKIPPED.append("python: no python3")
    lib = h.write("py/pricing.py", PY)
    attach(h, "python", os.path.dirname(lib))
    h("addon", "look", "pricing-python", "--json")
    look = [json.loads(l) for l in h.out.splitlines() if l.strip()]
    ready = {r["call"] for r in look if r["group"] == "ready"}
    word = {r["call"] for r in look if r["group"] == "needs a word"}
    assert {"pricing.net", "pricing.shout"} <= ready and "pricing.untyped" in word, look
    r = h.try_("PRICING.NET", "120")
    assert abs(r["result"] - 100) < 1e-9, r
    r = h.try_("PRICING.NET", "-1")
    assert "below zero" in r.get("error", ""), r
    r = h.try_("PRICING.SHOUT", "grüße")
    assert r["result"] == "GRÜSSE", r
    h.table([120, 240, None])
    out = h.sql("SELECT id, pricing.net(net) AS n FROM t ORDER BY id")
    got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
    ns = [r["n"] if isinstance(r, dict) else r[1] for r in got]
    assert abs(ns[0] - 100) < 1e-9 and abs(ns[1] - 200) < 1e-9 and ns[2] is None, ns


JS = '''
export function net(gross, rate) { if (gross < 0) throw new RangeError("below zero"); return gross / (1 + (rate ?? 0.2)); }
export function shout(s) { return s.toUpperCase(); }
export function nothing(a) { return a; }
'''
DTS = '''
export declare function net(gross: number, rate?: number): number;
export declare function shout(s: string): string;
'''


def javascript(h):
    if not have("node"):
        return SKIPPED.append("javascript: no node")
    h.write("js/pricing.mjs", JS)
    h.write("js/pricing.d.mts", DTS)
    attach(h, "javascript", h.dir + "/js")
    h("addon", "look", "pricing-js", "--json")
    look = [json.loads(l) for l in h.out.splitlines() if l.strip()]
    ready = {r["call"] for r in look if r["group"] == "ready"}
    assert {"pricing.mjs.net", "pricing.mjs.shout"} <= ready, look
    r = h.try_("PRICING.NET", "120")
    assert abs(r["result"] - 100) < 1e-9, r
    r = h.try_("PRICING.SHOUT", "abc")
    assert r["result"] == "ABC", r
    r = h.try_("PRICING.NET", "-3")
    assert "below zero" in r.get("error", ""), r


def typescript(h):
    if not have("node") or int(subprocess.run(["node", "-p", "process.versions.node.split('.')[0]"], capture_output=True, text=True).stdout) < 24:
        return SKIPPED.append("typescript: no node that reads .ts files (24 or later)")
    h.write("ts/shop.ts", '''export interface Rate { value: number }
/** export function never(a: number): number; */
export function price(net: number, rate: number = 0.5): number { return net * (1 + rate); }
export function hello(name: string): string {
  const inner = { a: name };
  return `hi ${inner.a}`;
}
export function all(x: number[]): number { let s = 0; for (const v of x) s += v; return s; }
''')
    attach(h, "typescript", h.dir + "/ts")
    h("addon", "look", "pricing-js", "--json")
    look = [json.loads(l) for l in h.out.splitlines() if l.strip()]
    assert {r["call"] for r in look if r["group"] == "ready"} == {"shop.ts.price", "shop.ts.hello"}, look
    assert any(r["call"] == "shop.ts.all" for r in look), look                    # a list: it is not guessed, and the others work all the same
    assert h.try_("PRICING.PRICE", "100")["result"] == 150                        # the default of the library
    assert h.try_("PRICING.PRICE", "100", "0.25")["result"] == 125
    assert h.try_("PRICING.HELLO", "a")["result"] == "hi a"


JAVA = '''
package tax;
public final class Rates {
    public static double net(double gross, double rate) { if (gross < 0) throw new IllegalArgumentException("below zero"); return gross / (1 + rate); }
    public static String shout(String s) { return s.toUpperCase(); }
    public static long twice(long x) { return Math.multiplyExact(x, 2); }
}
'''


def java(h):
    if not (have("java") and have("javac") and have("jar")):
        return SKIPPED.append("java: no java, javac or jar")
    src = h.write("j/src/tax/Rates.java", JAVA)
    subprocess.run(["javac", "-proc:none", "-d", h.dir + "/j/classes", src], check=True)
    subprocess.run(["jar", "cf", h.dir + "/j/tax.jar", "-C", h.dir + "/j/classes", "."], check=True)
    attach(h, "java", h.dir + "/j/tax.jar", "--set", "memory=4096")
    h("addon", "look", "pricing-java", "--json")
    look = [json.loads(l) for l in h.out.splitlines() if l.strip()]
    ready = {r["name"] for r in look if r["group"] == "ready"}
    assert {"NET", "SHOUT", "TWICE"} <= ready, look
    r = h.try_("PRICING.NET", "120", "0.2")
    assert abs(r["result"] - 100) < 1e-9, r
    r = h.try_("PRICING.TWICE", "21")
    assert r["result"] == 42, r
    r = h.try_("PRICING.TWICE", "9223372036854775807")
    assert "overflow" in r.get("error", ""), r


CPP_H = '''
#pragma once
#include <string>
#include <stdexcept>
namespace pricing {
inline double net(double gross, double rate) { if (gross < 0) throw std::domain_error("below zero"); return gross / (1 + rate); }
inline std::string shout(std::string s) { for (auto &c : s) if (c >= 'a' && c <= 'z') c = char(c - 32); return s; }
}
'''
CPP_WORDS = {"header": "pricing.hpp", "func": [
    {"name": "NET", "call": "pricing::net", "in": [{"name": "gross", "type": "number"}, {"name": "rate", "type": "number", "default": "0.2"}], "out": "number"},
    {"name": "SHOUT", "call": "pricing::shout", "in": [{"name": "s", "type": "text"}], "out": "text"}]}
RS = '''
pub fn net(gross: f64, rate: f64) -> Result<f64, String> { if gross < 0.0 { Err("below zero".into()) } else { Ok(gross / (1.0 + rate)) } }
pub fn shout(s: String) -> String { s.to_uppercase() }
'''
RS_WORDS = {"func": [
    {"name": "NET", "call": "pricing::net", "in": [{"name": "gross", "type": "number"}, {"name": "rate", "type": "number", "default": "0.2"}], "out": "number"},
    {"name": "SHOUT", "call": "pricing::shout", "in": [{"name": "s", "type": "text"}], "out": "text"}]}


def compiled(h, lang, lib, words, tool):
    """C++ and Rust: built by the user's compiler, which has to be linked first (vcol dev)"""
    path = shutil.which(tool)
    if tool == "rust":                                                # rustup's rustc needs the real HOME: the toolchain's own one is linked
        import glob
        found = sorted(glob.glob(os.path.expanduser("~/.rustup/toolchains/*/bin/rustc")))
        path = found[-1] if found else shutil.which("rustc")
    h("dev", "on", tool, path, code=None)
    if tool == "rust":                                                # rustc links with a C compiler
        for cc in ("clang",) if MAC else ("gcc", "clang"):
            if shutil.which(cc):
                h("dev", "on", cc, shutil.which(cc), code=None)
    if h.err.strip() and "on" not in h.out + h.err:
        return SKIPPED.append("%s: vcol dev on %s: %s" % (lang, tool, h.err.strip()[-200:]))
    attach(h, lang, lib, "--words", h.write(lang + ".json", json.dumps(words)), code=None)
    if "is not linked" in h.err:
        return SKIPPED.append("%s: the compiler is not linked here: %s" % (lang, h.err.strip()[-200:]))
    assert "becomes the add-on" in h.err, h.out + h.err
    r = h.try_("PRICING.NET", "120")
    assert abs(r["result"] - 100) < 1e-9, r
    r = h.try_("PRICING.NET", "-1")
    assert "below zero" in r.get("error", ""), r
    r = h.try_("PRICING.SHOUT", "abc")
    assert r["result"] == "ABC", r


def cpp(h):
    if not have(CPP):
        return SKIPPED.append("cpp: no g++")
    compiled(h, "cpp", os.path.dirname(h.write("cpp/pricing.hpp", CPP_H)), CPP_WORDS, CPP)


def rust(h):
    if not have("rustc"):
        return SKIPPED.append("rust: no rustc")
    compiled(h, "rust", h.write("rs/pricing.rs", RS), RS_WORDS, "rust")


def refused_words(h):
    if not have(CPP):
        return SKIPPED.append("refused_words: no g++")
    lib = os.path.dirname(h.write("cpp/pricing.hpp", CPP_H))
    for bad in ({"header": "pricing.hpp", "func": [{"name": "X", "call": "system(\"rm\")", "in": [], "out": "number"}]},
                {"header": "../etc/passwd", "func": [{"name": "X", "call": "f", "in": [], "out": "number"}]},
                {"header": "pricing.hpp", "link": ["-Wl,--wrap"], "func": [{"name": "X", "call": "f", "in": [], "out": "number"}]},
                {"header": "pricing.hpp", "func": [{"name": "X", "call": "f", "in": [{"name": "a", "type": "number", "default": "1); system(0"}], "out": "number"}]}):
        attach(h, "cpp", lib, "--words", h.write("bad.json", json.dumps(bad)), code=None)
        assert h.err and "becomes the add-on" not in h.err, (bad, h.out, h.err)


def no_words_for_c(h):
    lib = os.path.dirname(h.write("cpp/pricing.hpp", CPP_H))
    attach(h, "cpp", lib, code=None)
    assert "need words" in h.err, h.err


# ---------------------------------------------------------------- LibreOffice and ffmpeg (only when linked and allowed for formulas)
def office_unlinked(h):
    h.table([1])
    out = h.sql("SELECT office.sum(net, 2) FROM t", code=None)
    assert "office" in out.lower() or "libreoffice" in out.lower(), out
    out = h.sql("SELECT office.webservice(name) FROM t", code=None)
    assert out, out


def linked(h, name):
    """links the program, then gives it the second yes for formulas by hand (addon-office-ffmpeg.md: "functions" in "for"), as the guide says"""
    h("external", "link", name, "--yes")
    cfg = os.path.join(h.dir, "cfg", "vcol", "addon.json")
    text = open(cfg).read()
    return cfg, text


def office(h):
    if not (shutil.which("soffice") or shutil.which("libreoffice")):
        return SKIPPED.append("office: no LibreOffice")
    h.table([4, 9, None])
    cfg, text = linked(h, "libreoffice")
    out = h.sql("SELECT office.sqrt(net) FROM t", code=None)          # linked for viewers only: not yet for formulas
    assert "functions" in out, out
    open(cfg, "w").write(text.replace('"for": ["viewers"]', '"for": ["viewers", "functions"]'))
    h("addon", "sync", "--yes")
    for round in range(2):                                            # the first builds the profile, the second uses it
        t = time.time()
        out = h.sql("SELECT id, office.sqrt(net) AS r, office.upper(name) AS u FROM t ORDER BY id")
        got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
        assert [(r["r"], r["u"]) for r in got] == [(2.0, "N0"), (3.0, "N1"), (None, "N2")], got
    assert time.time() - t < 30, "a call with the profile there took %.0f s" % (time.time() - t)
    for bad in ("office.webservice(name)", "office.indirect(name)", "office.nosuchfunction(net)"):
        out = h.sql("SELECT %s FROM t" % bad, code=None)
        assert out and "rows" not in out, (bad, out)
    assert not [f for f in os.listdir("/tmp") if f.startswith("OSL_PIPE_") and "SingleOfficeIPC_" in f and os.stat("/tmp/" + f).st_uid == os.getuid()
                and os.path.getmtime("/tmp/" + f) > t - 5], "LibreOffice left its pipe in /tmp"


def ffmpeg(h):
    if not shutil.which("ffmpeg"):
        return SKIPPED.append("ffmpeg: no ffmpeg")
    png = os.path.join(h.dir, "p.png")
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=c=red:s=4x2", "-frames:v", "1", png], check=True)
    h("init", "s.vcol")
    h("sql", "s.vcol", "CREATE TABLE pics (id int primary key, p blob); INSERT INTO pics VALUES (1, x'%s')" % open(png, "rb").read().hex())
    cfg, text = linked(h, "ffmpeg")
    out = h.sql("SELECT ffmpeg.filter(p, 'hflip') FROM pics", code=None)
    assert "functions" in out, out
    open(cfg, "w").write(text.replace('"for": ["viewers"]', '"for": ["viewers", "functions"]'))
    h("addon", "sync", "--yes")
    out = h.sql("SELECT length(ffmpeg.filter(p, 'scale', 'w=8:h=6')) AS n, ffmpeg.filter(p, 'hflip') AS f FROM pics")
    got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
    assert got[0]["n"] > 50 and "89504e47" in got[0]["f"], got
    for bad in ("'movie', 'filename=/etc/passwd'", "'scale', 'w=8:h=6;x'", "'drawtext', 'textfile=/etc/passwd'", "'scale', 'file=1'"):
        out = h.sql("SELECT ffmpeg.filter(p, %s) FROM pics" % bad, code=None)
        assert "rows" not in out and out, (bad, out)


HELPER = """
import vcol_addon as va

@va.function(same=True)
def gross(net: float, rate: float = 0.2) -> float:
    if net < 0:
        raise ValueError("below zero")
    return net * (1 + rate)

@va.function(name="SUM2", kind="all")
def total(values: list[float]) -> float:
    return sum(v for v in values if v is not None)

va.main("helper", "1.0", "Apache-2.0")
"""


def python_helper(h):
    """an add-on written with sdks/python/vcol_addon.py by its author"""
    if not have("python3"):
        return SKIPPED.append("python_helper: no python3")
    d = os.path.join(h.dir, "helper")
    h.write("helper/wrapper.py", HELPER)
    shutil.copy(os.path.join(os.path.dirname(VCOL), "..", "..", "sdks", "python", "vcol_addon.py"), d)
    h("addon", "add", d, "--with", shutil.which("python3"), "--yes")
    r = h.try_("HELPER.GROSS", "100")
    assert abs(r["result"] - 120) < 1e-9, r
    r = h.try_("HELPER.GROSS", "-1")
    assert "below zero" in r.get("error", ""), r
    r = h.try_("HELPER.SUM2", "1", "2", "3.5")
    assert abs(r["result"] - 6.5) < 1e-9, r
    h.table([10, None, 30])
    out = h.sql("SELECT id, helper.gross(net, 1) AS g FROM t ORDER BY id")
    got = out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out
    assert [r["g"] for r in got] == [20, None, 60], got


PROBE = r"""
import socket, sys, os
out = sys.argv[1]
said = []
def tried(what, f):
    try:
        f(); said.append(what + " reached")
    except OSError as e:
        said.append(what + " refused " + (e.strerror or str(e)))
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
tried("outside stream", lambda: s.connect(out + "/stream"))
tried("datagram", lambda: socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM).sendto(b"x", out + "/dgram"))
tried("packet", lambda: socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET).connect(out + "/stream"))
tried("tcp", lambda: socket.create_connection(("127.0.0.1", 9), 1))
own = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
own.bind(os.path.join(os.getcwd(), "own")); own.listen(1)
said.append("own listens")
print("|".join(said))
"""


def work_sockets(h):
    """net=2 (LibreOffice): its own socket, but no way to one outside, such as the session bus or Docker"""
    import socket
    room, out = os.path.join(h.dir, "room"), os.path.join(h.dir, "outside")
    os.makedirs(room); os.makedirs(out)
    with open(os.path.join(room, "probe.py"), "w") as f:
        f.write(PROBE)
    st = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); st.bind(os.path.join(out, "stream")); st.listen(4); st.setblocking(False)
    dg = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); dg.bind(os.path.join(out, "dgram")); dg.setblocking(False)
    p = subprocess.run([VCOL, "__work", "dir=" + room, "write=" + room, "hold=" + os.path.join(room, "hold"), "memory=512", "threads=8", "net=2", "--", shutil.which("python3"), "-I", os.path.join(room, "probe.py"), out],
                       capture_output=True, text=True, timeout=60, env=h.env)
    assert p.returncode == 0, (p.returncode, p.stderr[-400:])
    assert p.stderr.startswith("locks") and "network" in p.stderr.splitlines()[0], p.stderr[:200]
    said = p.stdout.strip().split("|")
    assert all("refused" in x for x in said[:4]), said
    assert said[4] == "own listens", said
    for what, f in (("stream", st.accept), ("datagram", lambda: dg.recv(10))):
        try:
            f(); raise AssertionError("something reached the %s socket outside" % what)
        except BlockingIOError:
            pass
    st.close(); dg.close()


# ---------------------------------------------------------------- the audit of 2026-12-31 (.dmp/design/addon-audit.md)
def result(r):
    assert "error" not in r, r
    return r["result"]


PY2 = '''
from __future__ import annotations
import os
from decimal import Decimal
from typing import Optional
print("hello while loading")
def loud(a: float) -> float:
    print("hi"); os.write(1, b"raw bytes to fd 1"); return a * 2
def cut(a: float) -> int: return a
def tab(a: str, sep: str = "\\t", q: str = 'say "x"\\n') -> str: return a + sep + q
def big(a: int) -> int: return a * 10 ** 18
def maybe(a: float, rate: float | None = None) -> Optional[float]: return None if a < 0 else a * (2 if rate is None else rate)
def money(a: Decimal) -> Decimal: return a
def third(a: float) -> Decimal: return Decimal(a) / 3
def leave(a: float) -> float: raise SystemExit("bye")
def listen(a: float) -> float:
    import sys
    return float(len(sys.stdin.read())) + a
'''


def python_exact(h):
    if not have("python3"):
        return SKIPPED.append("python_exact: no python3")
    attach(h, "python", h.write("py/pricing.py", PY2))
    assert result(h.try_("PRICING.LOUD", "2")) == 4
    assert "no whole number" in h.try_("PRICING.CUT", "2.7")["error"]
    assert result(h.try_("PRICING.CUT", "3")) == 3
    assert result(h.try_("PRICING.TAB", "a")) == 'a\tsay "x"\n'
    assert "too large" in h.try_("PRICING.BIG", "100")["error"]
    assert result(h.try_("PRICING.MAYBE", "3")) == 6 and result(h.try_("PRICING.MAYBE", "-3")) is None
    assert result(h.try_("PRICING.MONEY", "12.34")) == 12.34
    assert "places" in h.try_("PRICING.THIRD", "1")["error"]
    assert "bye" in h.try_("PRICING.LEAVE", "1")["error"]
    assert result(h.try_("PRICING.LISTEN", "1")) == 1                 # what it reads is empty, never a message of Vcol
    h.table([1, 100, 2])
    got = rows(h.sql("SELECT id, pricing.tab(name) AS t, CASE WHEN id <> 1 THEN pricing.big(net) END AS b FROM t ORDER BY id"))
    assert [r["b"] for r in got] == [10 ** 18, None, 2 * 10 ** 18] and got[0]["t"] == 'n0\tsay "x"\n', got      # the one bad row is not used


def rows(out):
    return out[0]["rows"] if isinstance(out[0], dict) and "rows" in out[0] else out


def python_package(h):
    if not have("python3"):
        return SKIPPED.append("python_package: no python3")
    h.write("pricing/__init__.py", "from .rates import vat\n")
    h.write("pricing/rates.py", "from . import base\ndef vat(a: float) -> float: return a * base.RATE\n")
    h.write("pricing/base.py", "RATE = 1.5\n")
    attach(h, "python", h.dir + "/pricing")
    assert result(h.try_("PRICING.VAT", "2")) == 3


def words_defaults(h):
    """defaults given as numbers, not as texts"""
    if not have("python3"):
        return SKIPPED.append("words_defaults: no python3")
    w = {"func": [{"name": "F", "call": "pricing.f", "in": [{"name": "a", "type": "number"}, {"name": "b", "type": "number", "default": 0.5}, {"name": "c", "type": "yesno", "default": True}], "out": "number"},
                  {"name": "G", "call": "pricing.g", "in": [{"name": "a", "type": "number"}, {"name": "b", "type": "number", "default": "null"}], "out": "number"}]}
    attach(h, "python", h.write("py/pricing.py", "def f(a, b, c): return a * b if c else -1.0\ndef g(a, b=7): return a * b\n"), "--words", h.write("w.json", json.dumps(w)))
    assert result(h.try_("PRICING.F", "3")) == 1.5
    assert result(h.try_("PRICING.G", "3")) == 21                     # left out: the default of the library itself


def lazy_inputs(h):
    shop(h)
    h.table([0, 5, 10])
    got = rows(h.sql("SELECT id, CASE WHEN id > 0 THEN shop.price(10 / id, 0) END AS p, CASE WHEN name = '7' THEN shop.price(CAST(name AS float), 0) ELSE 1 END AS q FROM t ORDER BY id"))
    assert [(r["p"], r["q"]) for r in got] == [(None, 1), (10, 1), (5, 1)], got
    out = h.sql("SELECT shop.price(10 / id, 0) AS p FROM t", code=None)
    assert "division by zero" in out, out                             # where the value is used the error stays


def large_blocks(h):
    """60 texts of 1 MB each go to the add-on in blocks of about 4 MiB"""
    shop(h)
    h.table([1])
    n = "a" * 1000
    h.write("b.sql", "CREATE TABLE b (id int primary key, s text); " + "; ".join("INSERT INTO b VALUES (%d, repeat('%s', 1000))" % (k, n) for k in range(60)))
    h("sql", "s.vcol", "-f", "b.sql")
    got = rows(h.sql("SELECT id, length(shop.label(s)) AS n FROM b ORDER BY id"))
    assert len(got) == 60 and all(r["n"] > 10 ** 6 for r in got), got[:3]


def stored(h):
    """a view that calls an add-on waits for a yes for its file"""
    shop(h)
    h.table([1, 2])
    h.sql("CREATE VIEW v AS SELECT id, shop.price(net, 0) AS p FROM t")
    assert "vcol addon allow" in h.sql("SELECT * FROM v", code=None)
    h("addon", "allow", "s.vcol", "other", "--yes")
    assert "vcol addon allow" in h.sql("SELECT * FROM v", code=None)  # the yes for another add-on is none
    h("addon", "allow", "s.vcol", "shop", "--yes")
    assert [r["p"] for r in rows(h.sql("SELECT * FROM v ORDER BY id"))] == [1, 2]
    h("addon", "allow", "s.vcol", "SHOP", "--off")
    assert "vcol addon allow" in h.sql("SELECT * FROM v", code=None)
    assert rows(h.sql("SELECT shop.price(net, 0) AS p FROM t ORDER BY id"))[0]["p"] == 1      # what the user writes needs none


JS2 = '''
console.log("hello while loading");
export function price(net, rate = 0.2) { console.log("hi"); return net * (1 + rate); }
export function cut(a) { return a; }
export function money(a) { return a; }
export function text(a) { return a > 1 ? 5 : "ok"; }
export function thrown(a) { throw "just a text"; }
'''


def javascript_exact(h):
    if not have("node"):
        return SKIPPED.append("javascript_exact: no node")
    h.write("js/pricing.mjs", JS2)
    h.write("js/pricing.d.mts", "export declare function price(net: number, rate?: number): number;\nexport declare function text(a: number): string;\nexport declare function thrown(a: number): number;\n")
    f = lambda n, i, o: {"name": n.upper(), "call": "pricing.mjs." + n, "in": [{"name": "a", "type": i}], "out": o}
    attach(h, "javascript", h.dir + "/js", "--words", h.write("w.json", json.dumps({"func": [f("cut", "number", "whole"), f("money", "decimal(2)", "decimal(2)")]})))
    assert abs(result(h.try_("PRICING.PRICE", "100")) - 120) < 1e-9 and result(h.try_("PRICING.PRICE", "100", "1")) == 200
    assert "no whole number" in h.try_("PRICING.CUT", "2.7")["error"]
    assert result(h.try_("PRICING.MONEY", "12.34")) == 12.34 and result(h.try_("PRICING.MONEY", "-0.05")) == -0.05
    assert "number where a text" in h.try_("PRICING.TEXT", "2")["error"] and result(h.try_("PRICING.TEXT", "1")) == "ok"
    assert h.try_("PRICING.THROWN", "2")["error"] == "just a text"


JAVA2 = '''
public final class P {
    static { System.out.println("loading"); }
    public static double loud(double a) { System.out.println("hi"); return a; }
    public static double sum(double first, double... more) { double s = first; for (double x : more) s += x; return s; }
    public static double half(long a) { return a / 2.0; }
    public static double total(double[] v) { double s = 0; for (double x : v) s += x; return s; }
    public static int small(int a) { return a; }
}
'''


def java_exact(h):
    if not (have("java") and have("javac") and have("jar")):
        return SKIPPED.append("java_exact: no java, javac or jar")
    src = h.write("j/P.java", JAVA2)
    subprocess.run(["javac", "-proc:none", "-d", h.dir + "/c", src], check=True)
    subprocess.run(["jar", "cf", h.dir + "/p.jar", "-C", h.dir + "/c", "."], check=True)
    n = lambda name, **k: dict({"name": name, "type": "number"}, **k)
    w = [{"name": "SUM", "call": "P.sum", "in": [n("a"), n("b", repeated=True)], "out": "number"}, {"name": "HALF", "call": "P.half", "in": [{"name": "a", "type": "whole", "default": 5}], "out": "whole"},
         {"name": "TOTAL", "call": "P.total", "in": [n("v")], "out": "number", "kind": "all"}]
    attach(h, "java", h.dir + "/p.jar", "--set", "memory=4096", "--words", h.write("w.json", json.dumps({"func": w})))
    assert result(h.try_("PRICING.LOUD", "2")) == 2
    assert result(h.try_("PRICING.SUM", "1", "2", "3", "4")) == 10
    assert "no whole number" in h.try_("PRICING.HALF")["error"] and result(h.try_("PRICING.HALF", "4")) == 2
    assert result(h.try_("PRICING.TOTAL", "1", "2", "3.5")) == 6.5
    assert "too large" in h.try_("PRICING.SMALL", "5000000000")["error"]


KT = '''
package tax
fun net(gross: Double, rate: Double): Double { println("hi"); require(gross >= 0) { "below zero" }; return gross / (1 + rate) }
fun shout(s: String): String = s.uppercase()
fun maybe(a: Long): Long? = if (a < 0) null else a * 2
'''


def kotlin(h):
    kc = shutil.which("kotlinc")
    if not (have("java") and kc):
        return SKIPPED.append("kotlin: no java or kotlinc")
    src = h.write("k/Rates.kt", KT)
    subprocess.run([kc, src, "-include-runtime", "-d", h.dir + "/rates.jar"], check=True, capture_output=True)
    attach(h, "kotlin", h.dir + "/rates.jar", "--set", "memory=4096")
    assert abs(result(h.try_("PRICING.NET", "120", "0.2")) - 100) < 1e-9
    assert "below zero" in h.try_("PRICING.NET", "-1", "0.2")["error"]
    assert result(h.try_("PRICING.SHOUT", "grüße")) == "GRÜSSE"
    assert result(h.try_("PRICING.MAYBE", "4")) == 8 and result(h.try_("PRICING.MAYBE", "-4")) is None


RB = '''
puts "loading"
module TaxRates
  def self.net(gross, rate = 0.25) = (puts "hi"; raise ArgumentError, "below zero" if gross < 0; gross / (1 + rate))
  def self.shout(s) = s.upcase
  def self.cut(a) = a
  def self.day(d) = d + 1
  def self.bytes(a) = "\\xff"
  def self.quit(a) = exit
end
'''


def ruby(h):
    rb = shutil.which("ruby")
    if not rb:
        return SKIPPED.append("ruby: no ruby")
    f = lambda n, o, *i: {"name": n.upper(), "call": "TaxRates." + n, "in": list(i), "out": o}
    a = lambda t: {"name": "a", "type": t}
    w = {"func": [f("net", "number", a("number"), {"name": "rate", "type": "number", "default": "null"}), f("shout", "text", a("text")), f("cut", "whole", a("number")), f("day", "date", a("date")), f("bytes", "text", a("number")), f("quit", "number", a("number"))]}
    attach(h, "ruby", h.write("rb/tax_rates.rb", RB), "--words", h.write("w.json", json.dumps(w)))
    assert abs(result(h.try_("PRICING.NET", "125")) - 100) < 1e-9 and result(h.try_("PRICING.NET", "120", "1")) == 60
    assert "below zero" in h.try_("PRICING.NET", "-1")["error"]
    assert result(h.try_("PRICING.SHOUT", "grüße")) == "GRÜSSE"
    assert "no whole number" in h.try_("PRICING.CUT", "2.7")["error"]
    assert result(h.try_("PRICING.DAY", "20000")) == 20001
    assert "UTF-8" in h.try_("PRICING.BYTES", "1")["error"] and "SystemExit" in h.try_("PRICING.QUIT", "1")["error"]


def stand_in(h):
    """a manager of versions on PATH is not taken for the language"""
    real = h.write("mgr/manager", b"\x7fELF no program")
    os.chmod(real, 0o755)
    os.makedirs(h.dir + "/shims")
    os.symlink(real, h.dir + "/shims/ruby")
    h.write("rb/x.rb", "module X; end")
    was = h.env["PATH"]
    h.env["PATH"] = h.dir + "/shims"
    attach(h, "ruby", h.dir + "/rb", code=None)
    h.env["PATH"] = was
    assert "stand-in" in h.err, h.err


CPP2 = '''
#pragma once
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
namespace pricing {
inline long twice(int a) { return 2L * a; }
inline double half(long a) { return a / 2.0; }
inline double loud(double a) { std::printf("hi\\n"); std::fflush(stdout); return a; }
inline double bad(double) { std::string s(199, 'x'); throw std::runtime_error(s + "\\xC3\\xA9\\xC3\\xA9"); }
template <class T> T larger(T a, T b) { return a < b ? b : a; }
inline std::vector<int64_t> upto(long n) { std::vector<int64_t> v; for (long k = 0; k < n; k++) v.push_back(k); return v; }
inline std::string raw(double) { return "\\xff"; }
}
'''
RS2 = '''
pub fn upto(a: i64) -> Vec<i64> { (0..a).collect() }
pub fn loud(a: f64) -> f64 { println!("hi"); a }
'''


def glue(h, lang, lib, tool, extra, funcs):
    path = shutil.which(tool)
    if tool == "rust":
        import glob
        path = (sorted(glob.glob(os.path.expanduser("~/.rustup/toolchains/*/bin/rustc"))) or [shutil.which("rustc")])[-1]
        h("dev", "on", CC, shutil.which(CC), code=None)
    h("dev", "on", tool, path, code=None)
    attach(h, lang, lib, "--words", h.write(lang + ".json", json.dumps(dict(extra, func=funcs))), code=None)
    assert "becomes the add-on" in h.err, h.out + h.err


def cpp_exact(h):
    if not have(CPP):
        return SKIPPED.append("cpp_exact: no g++")
    f = lambda n, o, *i: {"name": n.upper(), "call": "pricing::" + n, "in": [{"name": "a%d" % k, "type": t} for k, t in enumerate(i)], "out": o}
    glue(h, "cpp", os.path.dirname(h.write("cpp/pricing.hpp", CPP2)), CPP, {"header": "pricing.hpp"},
         [f("twice", "whole", "whole"), f("half", "whole", "whole"), f("loud", "number", "number"), f("bad", "number", "number"), f("larger", "whole", "whole", "whole"), f("upto", "list of whole", "whole"), f("raw", "text", "number")])
    assert result(h.try_("PRICING.TWICE", "21")) == 42 and "out of the range" in h.try_("PRICING.TWICE", "5000000000")["error"]
    assert result(h.try_("PRICING.HALF", "4")) == 2 and "no whole number" in h.try_("PRICING.HALF", "5")["error"]
    assert result(h.try_("PRICING.LOUD", "3")) == 3
    assert h.try_("PRICING.BAD", "1")["error"] == "x" * 199
    assert result(h.try_("PRICING.LARGER", "5000000000", "3")) == 5000000000
    assert "UTF-8" in h.try_("PRICING.RAW", "1")["error"]
    h.try_("PRICING.UPTO", "3")


def rust_exact(h):
    if not have("rustc"):
        return SKIPPED.append("rust_exact: no rustc")
    f = lambda n, i, o: {"name": n.upper(), "call": "pricing::" + n, "in": [{"name": "a", "type": i}], "out": o}
    glue(h, "rust", h.write("rs/pricing.rs", RS2), "rust", {}, [f("upto", "whole", "list of whole"), f("loud", "number", "number")])
    h.try_("PRICING.UPTO", "3")
    assert result(h.try_("PRICING.LOUD", "3")) == 3
    attach(h, "rust", h.write("rs/other.rs", "pub fn f(a: f64) -> f64 { let x: i64 = a; 1.0 }"), "--words", h.write("o.json", json.dumps({"func": [dict(f("f", "number", "number"), call="other::f")]})), code=None)
    assert "mismatched types" in h.err, h.err                         # what the compiler says is shown


def allow_formulas(cfg, text, **more):
    j = json.loads(text)
    for e in j["addons"]:
        e["for"] = ["viewers", "functions"]
        e.update(more)
    open(cfg, "w").write(json.dumps(j))


def limits(h):
    """the limits of addon.json hold for LibreOffice and ffmpeg in formulas too"""
    if not shutil.which("ffmpeg"):
        return SKIPPED.append("limits: no ffmpeg")
    h.table([1])
    cfg, text = linked(h, "ffmpeg")
    q = "SELECT ffmpeg.filter(x'00', 'hflip') AS r FROM t"
    for lim, why in (({"for-users": "nobody"}, "not for this account"), ({"until": "2020-01-01"}, "allowed until"), ({"ask": "yes"}, "cannot be kept")):
        allow_formulas(cfg, text, limits=lim)
        out = h.sql(q, code=None)
        assert why in out, (lim, out)
    allow_formulas(cfg, text)
    out = h.sql(q, code=None)
    assert "kind of picture" in out, out
    j = json.loads(text)
    j["addons"][0].pop("for")
    open(cfg, "w").write(json.dumps(j))
    out = h.sql(q, code=None)
    assert '"functions"' in out, out                                  # an entry without "for" is no second yes


def office_types(h):
    if not (shutil.which("soffice") or shutil.which("libreoffice")):
        return SKIPPED.append("office_types: no LibreOffice")
    h.table([5, 5, 7])
    cfg, text = linked(h, "libreoffice")
    allow_formulas(cfg, text)
    got = rows(h.sql("SELECT id, office.text(net, '000') AS t, office.date(2026, 12, 31) AS d, office.pi() AS p, office.isodd(net) AS o, office.upper('a  b' || chr(10) || '<&' || chr(9) || 'c') AS u, office.rept('x', 0) AS e FROM t ORDER BY id"))
    assert [r["t"] for r in got] == ["005", "005", "007"], got
    r = got[1]
    assert r["d"].startswith("2026-12-31") and abs(r["p"] - 3.14159265358979) < 1e-14 and r["o"] is True and r["u"] == "A  B\n<&\tC" and r["e"] == "", r
    for bad in ("office.com.microsoft.webservice(name)", "office.org.libreoffice.rand.nv()", "office.randarray(1, 1)"):
        out = h.sql("SELECT %s FROM t" % bad, code=None)
        assert "not offered" in out, (bad, out)


def main():
    tests = [by_hand, in_sql, blanks_and_errors, where_and_limit, wrong_answers, hanging, missing, never_code, formulas,
             python, javascript, typescript, java, cpp, rust, refused_words, no_words_for_c, office_unlinked, office, ffmpeg, python_helper, work_sockets,
             python_exact, python_package, words_defaults, lazy_inputs, large_blocks, stored, javascript_exact, java_exact, kotlin, ruby, stand_in, cpp_exact, rust_exact, limits, office_types]
    if sys.argv[3:]:
        tests = [t for t in tests if t.__name__ in sys.argv[3:]]
    base, bad = os.path.realpath(tempfile.mkdtemp(prefix="af")), 0
    for t in tests:
        start = time.time()
        try:
            t(Home(base, t.__name__))
            print("%-18s %5.1f s  ok" % (t.__name__, time.time() - start), flush=True)
        except Exception as e:                                       # noqa: BLE001
            bad += 1
            print("%-18s %5.1f s  FAILED: %s" % (t.__name__, time.time() - start, str(e)[:3000]), flush=True)
    for s in SKIPPED:
        print("left out: " + s)
    if not bad:
        shutil.rmtree(base, ignore_errors=True)
    else:
        print("kept: " + base)
    sys.exit(1 if bad else 0)


main()
