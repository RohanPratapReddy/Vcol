"""Functions for formulas and SQL, written in Python: a small add-on of Vcol without any library of Vcol.

    import vcol_addon as va

    @va.function(same=True)
    def price(net: float, rate: float = 0.2) -> float:
        "price with tax"
        return net * (1 + rate)

    va.main("shop", "1.0", licence="own")

Then: vcol addon add ./shop.py --with /usr/bin/python3, and =SHOP.PRICE([net]) in a formula, or SELECT shop.price(net) FROM sales.

Vcol starts this file as a process of its own, behind its locks (no network, no files of yours), and sends whole blocks of rows. This module speaks the
messages of .dmp/design/addon-functions.md section 6 on the standard input and output, and nothing else. It needs only the standard library.

Types come from the annotations: float number, int whole, str text, bool yesno, bytes bytes, datetime.date date, datetime.datetime time, decimal.Decimal decimal.
A default makes an input optional. *args makes the last one repeated. An exception in a row makes that row an error (#VALUE! in a cell, the end of a SQL command),
with the text of the exception. kind="all": the function gets lists (whole columns) and gives one value; kind="list": it gives a list, one value per row of the answer.
No function of Vcol takes program code as an input: this module has none that does.
"""
import datetime as _dt
import decimal as _dec
import inspect as _inspect
import struct as _st
import sys as _sys

__all__ = ["function", "register", "parse_type", "default_text", "main"]

_PROTOCOL = 2
_HELLO, _CALL, _DESCRIPTION, _IS, _REFUSED, _COLUMNS, _FAILED = 1, 8, 64, 65, 67, 73, 74
_MORE, _PIECE = 128, 1 << 20
_NUMBER, _WHOLE, _DECIMAL, _TEXT, _YESNO, _DATE, _TIME, _BYTES, _LIST = range(1, 10)
_EPOCH = _dt.date(1970, 1, 1)
_EPOCH_T = _dt.datetime(1970, 1, 1, tzinfo=_dt.timezone.utc)
_KINDS = {"row": 1, "all": 2, "list": 3}
_functions = []
_WIDE = _dec.Context(prec=80)
_pipe = None                                                         # (from Vcol, to Vcol) once a library can no longer reach them


def _take_pipe():
    """The messages keep the standard input and output for themselves. What a library prints goes to the standard error, which Vcol notes; what it reads is empty."""
    global _pipe
    if _pipe is None:
        import os as _os
        o = _os.dup(1)
        _os.dup2(2, 1)
        i = _os.dup(0)
        r, w = _os.pipe()
        _os.close(w)
        _os.dup2(r, 0)
        _os.close(r)
        _pipe = (_os.fdopen(i, "rb"), _os.fdopen(o, "wb"))
    return _pipe


def _plain(t):
    """float | None and Optional[float] -> float: every result and every input may be blank"""
    a = [x for x in getattr(t, "__args__", ()) if x is not type(None)]
    return a[0] if len(a) == 1 and len(getattr(t, "__args__", ())) == 2 and getattr(t, "__origin__", None) is not dict else t


def signature(f):
    """with the types themselves, also where the file says `from __future__ import annotations` and they are texts"""
    try:
        return _inspect.signature(f, eval_str=True)
    except (NameError, SyntaxError, AttributeError, TypeError):      # a type that is not there while it runs, or a Python before 3.10
        return _inspect.signature(f)


def _type_of(t):
    t = _plain(t)
    if t is _inspect.Parameter.empty or t is float:
        return (_NUMBER, 0)
    if t is bool:
        return (_YESNO, 0)
    if t is int:
        return (_WHOLE, 0)
    if t is str:
        return (_TEXT, 0)
    if t is bytes:
        return (_BYTES, 0)
    if t is _dt.datetime:
        return (_TIME, 0)
    if t is _dt.date:
        return (_DATE, 0)
    if t is _dec.Decimal:
        return (_DECIMAL, 2)
    raise TypeError("vcol_addon: %r is no type that Vcol knows: float, int, str, bool, bytes, date, datetime, Decimal" % (t,))


def function(name=None, *, same=False, kind="row", places=2, blank="skip"):
    """Marks a function for formulas. name: as it stands behind the dot (PRICE); by default the name of the Python function in capitals."""
    if kind not in _KINDS:
        raise ValueError("kind is row, all or list")

    def take(f):
        sig = signature(f)
        inputs = []
        for p in sig.parameters.values():
            a = p.annotation
            if kind != "row" and getattr(a, "__origin__", None) is list and len(getattr(a, "__args__", ())) == 1:
                a = a.__args__[0]                                    # kind all or list: the function gets the whole column, list[float] is a column of numbers
            t = _type_of(a)
            if t[0] == _DECIMAL:
                t = (_DECIMAL, places)
            default = None if p.default is _inspect.Parameter.empty else default_text(p.default)
            inputs.append((p.name, t, default, p.kind == p.VAR_POSITIONAL, blank == "pass"))
        ra = sig.return_annotation
        if kind == "list" and getattr(ra, "__origin__", None) is list and len(getattr(ra, "__args__", ())) == 1:
            ra = ra.__args__[0]                                      # kind list gives a column back
        r = _type_of(ra)
        if r[0] == _DECIMAL:
            r = (_DECIMAL, places)
        about = (_inspect.getdoc(f) or "").splitlines()[0][:200] if _inspect.getdoc(f) else ""
        _functions.append({"name": (name or f.__name__).upper(), "inputs": inputs, "result": r, "kind": _KINDS[kind], "same": same, "about": about, "call": f})
        return f

    if callable(name):                                               # @va.function without brackets
        f, name = name, None
        return take(f)
    return take


_WORDS = {"number": _NUMBER, "whole": _WHOLE, "text": _TEXT, "yesno": _YESNO, "date": _DATE, "time": _TIME, "bytes": _BYTES}


def default_text(v):
    """A default as Vcol reads it: JSON text. None is a blank (null), a text stands in quotes."""
    import json as _json
    if isinstance(v, (str, bool, int, float)) or v is None:
        return _json.dumps(v, ensure_ascii=False)
    raise TypeError("a default of the type %s cannot be given to Vcol" % type(v).__name__)


def parse_type(s):
    """'number', 'decimal(2)', 'list of whole' -> (kind, inner), as columns.rs reads them."""
    s = s.strip()
    if s.startswith("list of "):
        k = _WORDS.get(s[8:].strip())
        if k not in (_NUMBER, _WHOLE, _YESNO, _DATE, _TIME):
            raise ValueError("a list of %s is not possible yet" % s[8:])
        return (_LIST, k)
    if s.startswith("decimal"):
        p = s[7:].strip("() ") or "2"
        return (_DECIMAL, int(p))
    if s not in _WORDS:
        raise ValueError("'%s' is no type: number, whole, decimal, text, yesno, date, time, bytes, list of .." % s)
    return (_WORDS[s], 0)


def register(name, call, inputs, result, kind="row", same=False, about=""):
    """For hosts that know the types from words, not from annotations. inputs: [(name, "number", default or None, repeated)]."""
    ins = [(n, parse_type(t), d if d is None or isinstance(d, str) else default_text(d), bool(r), False) for (n, t, d, r) in inputs]
    _functions.append({"name": name.upper(), "inputs": ins, "result": parse_type(result), "kind": _KINDS[kind], "same": same, "about": about[:200], "call": call})


# ---------------------------------------------------------------- bytes

def _u8(v): return _st.pack("<B", v)
def _u16(v): return _st.pack("<H", v)
def _u32(v): return _st.pack("<I", v)
def _text(s): b = s.encode(); return _u32(len(b)) + b


def _describe(name, version, licence):
    out = [_u32(_PROTOCOL), _text(name), _text(version), _text(licence), _u32(0), _u32(0), _u32(0), _text(""), _u32(len(_functions))]
    for f in _functions:
        out.append(_text(f["name"]))
        out.append(_u32(len(f["inputs"])))
        for (n, t, default, repeated, bpass) in f["inputs"]:
            out += [_text(n), _u8(t[0]), _u8(t[1]), _u8(default is not None), _text(default or ""), _u8(repeated), _u8(bpass), _text("")]
        out += [_u8(f["result"][0]), _u8(f["result"][1]), _u8(1), _u8(f["kind"]), _u8(bool(f["same"])), _text(f["about"])]
    return b"".join(out)


def _send(o, kind, body):
    at = 0
    while True:
        n = min(len(body) - at, _PIECE)
        more = at + n < len(body)
        o.write(_u8(kind | (_MORE if more else 0)) + b"\0\0\0" + _u32(n))
        o.write(body[at:at + n])
        at += n
        if not more:
            break
    o.flush()


def _receive(i):
    body, kind = b"", None
    while True:
        h = i.read(8)
        if not h:
            if kind is None:
                return None
            raise EOFError("a message that ends too early")
        if len(h) < 8 or h[1:4] != b"\0\0\0":
            raise EOFError("bytes that are no message")
        k, n = h[0] & ~_MORE & 0xFF, _st.unpack("<I", h[4:8])[0]
        b = i.read(n)
        if len(b) != n:
            raise EOFError("a message that ends too early")
        body += b
        kind = k
        if not h[0] & _MORE:
            return kind, body


def _size(kind): return {_NUMBER: 8, _WHOLE: 8, _DATE: 8, _TIME: 8, _DECIMAL: 16, _YESNO: 1}.get(kind, 0)


def _read_columns(b, count):
    cols, at = [], 0
    for _ in range(count):
        kind, flags, inner, _z, rows = _st.unpack_from("<BBBBI", b, at)
        at += 8
        blank = None
        if flags & 1:
            nb = (rows + 7) // 8
            blank = b[at:at + nb]
            at += nb
        s = _size(kind)
        vals = []
        if s:
            for r in range(rows):
                p = at + s * r
                if kind == _NUMBER: v = _st.unpack_from("<d", b, p)[0]
                elif kind == _WHOLE: v = _st.unpack_from("<q", b, p)[0]
                elif kind == _DATE: v = _EPOCH + _dt.timedelta(days=_st.unpack_from("<q", b, p)[0])
                elif kind == _TIME: v = _EPOCH_T + _dt.timedelta(microseconds=_st.unpack_from("<q", b, p)[0])
                elif kind == _YESNO: v = b[p] != 0
                else: v = _dec.Decimal(int.from_bytes(b[p:p + 16], "little", signed=True)).scaleb(-inner, _WIDE)
                vals.append(v)
            at += s * rows
        else:
            offs = _st.unpack_from("<%dI" % (rows + 1), b, at)
            at += 4 * (rows + 1)
            body = b[at:at + offs[-1]]
            at += offs[-1]
            for r in range(rows):
                piece = body[offs[r]:offs[r + 1]]
                if kind == _TEXT: vals.append(piece.decode())
                elif kind == _LIST:
                    fmt = {_NUMBER: "d", _WHOLE: "q", _DATE: "q", _TIME: "q", _YESNO: "B"}[inner]       # dates and times in a list stay numbers
                    vals.append(list(_st.unpack("<%d%s" % (len(piece) // _st.calcsize(fmt), fmt), piece)))
                else: vals.append(bytes(piece))
        if blank:
            vals = [None if blank[r // 8] >> (r % 8) & 1 else v for r, v in enumerate(vals)]
        cols.append(vals)
    return cols


def _exact(v, what):
    """A whole number, or an error: nothing is rounded in silence."""
    import operator as _op
    try:
        return _op.index(v)                                          # int, bool, whole numbers of numpy
    except TypeError:
        pass
    if isinstance(v, (str, bytes, bytearray)) or not hasattr(v, "__int__") or int(v) != v:
        raise TypeError("%r is no whole number, and %s was described" % (v, what))
    return int(v)


def _encode(t, v):
    """One value as bytes. What does not fit its type exactly is an error of its row."""
    kind, inner = t
    if kind == _NUMBER:
        if isinstance(v, (str, bytes, bytearray)):
            raise TypeError("a text where a number was described")
        return _st.pack("<d", float(v))
    if kind == _WHOLE:
        n = _exact(v, "a whole number")
        if not -(1 << 63) <= n < 1 << 63:
            raise OverflowError("%d is too large for a whole number of 64 bits" % n)
        return _st.pack("<q", n)
    if kind == _DATE:
        if isinstance(v, _dt.datetime):
            if v.time() != _dt.time():
                raise ValueError("%s has a time, and a date was described" % v)
            v = v.date()
        return _st.pack("<q", v.toordinal() - _EPOCH.toordinal())
    if kind == _TIME:
        if not isinstance(v, _dt.datetime):
            v = _dt.datetime(v.year, v.month, v.day)
        if v.tzinfo is None:
            v = v.replace(tzinfo=_dt.timezone.utc)
        d = v - _EPOCH_T
        return _st.pack("<q", (d.days * 86400 + d.seconds) * 1000000 + d.microseconds)
    if kind == _YESNO:
        if _exact(v, "yes or no") not in (0, 1):
            raise ValueError("%r is neither yes nor no" % (v,))
        return _u8(1 if v else 0)
    if kind == _DECIMAL:
        with _dec.localcontext() as c:
            c.prec = 80
            d = _dec.Decimal(v).scaleb(inner)
            n = d.to_integral_value(rounding=_dec.ROUND_HALF_UP)
            if n != d and not isinstance(v, float):                  # a float has no places of its own: it is rounded to those described; a Decimal says what it means
                raise ValueError("%s has more than %d places" % (v, inner))
        return int(n).to_bytes(16, "little", signed=True)
    if kind == _LIST:
        if inner == _NUMBER:
            return b"".join(_encode((_NUMBER, 0), x) for x in v)
        return b"".join(_encode((_YESNO if inner == _YESNO else _WHOLE, 0), x) for x in v)
    if kind == _TEXT:
        if not isinstance(v, str):
            raise TypeError("%s where a text was described" % type(v).__name__)
        return v.encode()
    if not isinstance(v, (bytes, bytearray, memoryview)):
        raise TypeError("%s where bytes were described" % type(v).__name__)
    return bytes(v)


def _write_column(t, vals):
    """vals: what _encode gave, None for a blank"""
    kind, inner = t
    rows, s = len(vals), _size(kind)
    blank = bytearray((rows + 7) // 8)
    anyb = False
    for r, v in enumerate(vals):
        if v is None:
            blank[r // 8] |= 1 << (r % 8)
            anyb = True
    body = b"".join((b"\0" * s) if v is None else v for v in vals)
    offs = b""
    if not s:
        at, o = 0, [0]
        for v in vals:
            at += len(v or b"")
            o.append(at)
        offs = _st.pack("<%dI" % len(o), *o)
    return _u8(kind) + _u8(1 if anyb else 0) + _u8(inner) + b"\0" + _u32(rows) + (bytes(blank) if anyb else b"") + offs + body


def _said(e):
    return ("%s: %s" % (type(e).__name__, e))[:200].encode("utf-8", "replace").decode()


def _call(f, cols, rows):
    """-> (result column, [(row, text)])"""
    failed, t = [], f["result"]
    if f["kind"] == 1:
        out = []
        left = [i[2] == "null" for i in f["inputs"]]                 # an input that was left out, whose default is nothing: the library's own default counts
        for r in range(rows):
            try:
                a = [c[r] for c in cols]
                while a and a[-1] is None and len(a) <= len(left) and left[len(a) - 1]:
                    a.pop()
                v = f["call"](*a)
                out.append(None if v is None else _encode(t, v))
            except (Exception, SystemExit) as e:                     # noqa: BLE001: whatever the library says is the text of that row
                out.append(None)
                failed.append((r, _said(e)))
        return _write_column(t, out), failed
    v = f["call"](*cols)
    return _write_column(t, [None if x is None else _encode(t, x) for x in ([v] if f["kind"] == 2 else v)]), failed


def _serve(i, o):
    pieces = None
    while True:
        m = _receive(i)
        if m is None:
            return 0
        kind, b = m
        if kind == _HELLO:
            _send(o, _IS, _ABOUT)
            continue
        if kind != _CALL:
            _send(o, _REFUSED, _u8(1) + _text("this add-on has only functions"))
            continue
        index, rows, count, more, _z = _st.unpack_from("<IIHBB", b, 0)
        f = _functions[index]
        cols = _read_columns(b[12:], count)
        if f["kind"] != 1:
            pieces = cols if pieces is None else [a + c for a, c in zip(pieces, cols)]
            if more:
                continue
            cols, pieces = pieces, None
        try:
            col, failed = _call(f, cols, rows)
        except (Exception, SystemExit) as e:                         # noqa: BLE001: the whole block failed
            _send(o, _FAILED, _u32(0xFFFFFFFF) + _text(_said(e)))
            continue
        for (r, t) in failed:
            _send(o, _FAILED, _u32(r) + _text(t))
        _send(o, _COLUMNS, _u16(1) + col)


_ABOUT = b""
if _sys.argv[1:] in (["describe"], ["serve"], ["look"], ["check"]):                                # before the libraries are loaded, which may print as well
    _take_pipe()


def main(name, version, licence="", look=None):
    """The entry of the add-on: `describe` and `serve` come from Vcol; `check` tries every function once with nothing. look: what `vcol addon look` shows (hosts)."""
    global _ABOUT
    words = _sys.argv[1:]
    if words == ["look"] and look is not None:
        import json as _json
        o = _take_pipe()[1]
        o.write(_json.dumps(look).encode())
        o.flush()
        raise SystemExit(0)
    base = name.split("-")[0]
    if not base.isalnum() or not base[0].isalpha() or name.lower() != name:
        raise SystemExit("vcol_addon: the name of an add-on with functions has small letters and digits only, and begins with a letter")
    if not _functions:
        raise SystemExit("vcol_addon: no function is marked with @vcol_addon.function")
    _ABOUT = _describe(name, version, licence)
    i, o = _take_pipe()
    if words == ["describe"]:
        _send(o, _DESCRIPTION, _ABOUT)
        raise SystemExit(0)
    if words == ["check"]:
        raise SystemExit(0)
    if words == ["serve"]:
        raise SystemExit(_serve(i, o))
    _sys.stderr.write("this is an add-on for Vcol: vcol addon add %s --with %s\n" % (_sys.argv[0], _sys.executable))
    raise SystemExit(2)
