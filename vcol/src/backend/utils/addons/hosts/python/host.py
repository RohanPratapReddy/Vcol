"""host.py: the host for libraries in Python (.dmp/design/addon-libraries.md). `vcol addon attach NAME --python DIR` lays it beside a copy of the library, with
vcol_addon.py and functions.json, and registers the folder as an add-on; Vcol starts it behind its locks like any other.

functions.json: {"addon": "shop-python", "version": "1", "licence": "", "modules": ["pricing"], "func": [words of the user]}
A word: {"name": "SCALE", "call": "pricing.scale", "in": [{"name": "values", "type": "list of number", "default": null, "repeated": false}], "out": "list of number", "kind": "row", "same": false, "on": true}

Found by itself: every public function of the named modules. Ready when all its inputs and its result are annotated with types that Vcol knows; else it needs a word.
Vcol never guesses: a function without types is not offered until the user says them."""
import importlib
import inspect
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(1, os.path.join(HERE, "lib"))
import vcol_addon as va  # noqa: E402

_PY = {float: "number", int: "whole", str: "text", bool: "yesno", bytes: "bytes"}


def _word(t):
    t = va._plain(t)
    if t in _PY:
        return _PY[t]
    import datetime
    import decimal
    if t is datetime.datetime:
        return "time"
    if t is datetime.date:
        return "date"
    if t is decimal.Decimal:
        return "decimal(2)"
    o = getattr(t, "__origin__", None)
    a = getattr(t, "__args__", ())
    if o is list and len(a) == 1 and a[0] in (float, int, bool):
        return "list of " + _PY[a[0]]
    return None


def main():
    with open(os.path.join(HERE, "functions.json"), encoding="utf-8") as f:
        cfg = json.load(f)
    words = {w.get("call"): w for w in cfg.get("func", []) if isinstance(w, dict) and w.get("call")}
    ready, word, never = [], [], []
    seen = set()
    for m in cfg.get("modules", []):
        try:
            mod = importlib.import_module(m)
        except (Exception, SystemExit) as e:                         # noqa: BLE001: whatever stops it, the user sees it
            never.append({"call": m, "why": "it cannot be loaded: %s: %s" % (type(e).__name__, str(e)[:160])})
            continue
        for n, obj in inspect.getmembers(mod, callable):
            if n.startswith("_") or inspect.isclass(obj) or getattr(obj, "__module__", m) not in (m, None) and not str(getattr(obj, "__module__", "")).startswith(m):
                continue
            call = "%s.%s" % (m, n)
            seen.add(call)
            w = words.get(call)
            if w is not None:
                if w.get("on", True) is False:
                    continue
                try:
                    ins = [(i["name"], i["type"], i.get("default"), i.get("repeated", False)) for i in w.get("in", [])]
                    va.register(w.get("name", n), obj, ins, w["out"], w.get("kind", "row"), bool(w.get("same", False)), (inspect.getdoc(obj) or "").split("\n")[0])
                    ready.append({"call": call, "name": w.get("name", n).upper(), "from": "word"})
                except Exception as e:                               # noqa: BLE001
                    word.append({"call": call, "why": "the word for it is wrong: %s" % e})
                continue
            try:
                sig = va.signature(obj)
            except (TypeError, ValueError):
                word.append({"call": call, "why": "Python does not say its inputs (a function written in C): give them"})
                continue
            ins, missing = [], []
            for p in sig.parameters.values():
                if p.kind in (p.KEYWORD_ONLY, p.VAR_KEYWORD):
                    if p.default is p.empty and p.kind == p.KEYWORD_ONLY:
                        missing.append("%s is a name-only input" % p.name)
                    continue
                t = _word(p.annotation) if p.annotation is not p.empty else None
                if t is None:
                    missing.append("the type of %s" % p.name)
                    continue
                try:
                    d = None if p.default is p.empty else va.default_text(p.default)
                except TypeError as e:
                    missing.append("the default of %s: %s" % (p.name, e))
                    continue
                ins.append((p.name, t, d, p.kind == p.VAR_POSITIONAL))
            r = _word(sig.return_annotation) if sig.return_annotation is not sig.empty else None
            if r is None:
                missing.append("the type of its result")
            if missing:
                word.append({"call": call, "why": "missing: " + ", ".join(missing)})
                continue
            try:
                va.register(n, obj, ins, r, "row", False, (inspect.getdoc(obj) or "").split("\n")[0])
                ready.append({"call": call, "name": n.upper(), "from": "types"})
            except Exception as e:                                   # noqa: BLE001
                never.append({"call": call, "why": str(e)[:200]})
    for c in words:
        if c not in seen:
            never.append({"call": c, "why": "there is a word for it, and the library has no such function"})
    va.main(cfg["addon"], cfg.get("version", "1"), cfg.get("licence", ""), look={"ready": ready, "word": word, "not": never})


if __name__ == "__main__":
    main()
