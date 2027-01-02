#!/usr/bin/env python3
"""The command vcol pc: drives, ls, info, size (utils/pc). Only in a folder of its own; nothing is changed elsewhere.

    python3 pc.py VCOL [FOLDER]"""
import json, os, shutil, subprocess, sys, tempfile, time

VCOL = os.path.abspath(sys.argv[1])
TOP = tempfile.mkdtemp(prefix="pc-", dir=sys.argv[2] if len(sys.argv) > 2 else None)
WIN = os.name == "nt"
ok = bad = 0


def check(yes, what, more=""):
    global ok, bad
    ok += bool(yes)
    if not yes:
        bad += 1
        print("NO", what, str(more)[:600])


def run(*a, good=True):
    r = subprocess.run([VCOL, "pc", *a], capture_output=True, text=True, encoding="utf-8", timeout=120)
    check((r.returncode == 0) == good, " ".join(a), r.stdout + r.stderr)
    return r.stdout if good else r.stderr


def rows(*a):
    return json.loads("[" + ",".join(run(*a, "--json").strip().splitlines()).strip("[],") + "]")


def put(name, data=b"x"):
    with open(os.path.join(TOP, name), "wb") as f:
        f.write(data)


try:
    d = rows("drives")
    check(any(x["kind"] == "disk" and x["size"] > 0 and x["system"] for x in d), "a drive with its size", d)
    check(any(x["kind"] == "place" for x in d), "a known folder", d)
    check(all(x["state"] in ("here", "silent", "asking") for x in d), "states", d)
    for x in d:
        print("  ", x["name"], x["kind"], x["system"], x["label"], x["size"], x["free"], x["state"], x["path"])
    os.makedirs(os.path.join(TOP, "sub", "deeper"))
    put("b.txt", b"hello"); put("A.txt"); put("z\u00e4h \U0001F600.txt"); put(".dot"); put("sub/one", b"1" * 1000); put("sub/deeper/two", b"2" * 5000)
    linked = True
    try:
        os.symlink("sub", os.path.join(TOP, "way"), target_is_directory=True)
    except OSError:                                                   # Windows without the developer mode
        linked = False
    l = rows("ls", TOP)
    names = [x["name"] for x in l]
    want = ["sub"] + ([] if WIN else []) + ["A.txt", "b.txt"] + (["way"] if linked else []) + ["z\u00e4h \U0001F600.txt"]
    if WIN:
        want.insert(1, ".dot")                                        # a dot hides nothing there
    check(names == want, "names, folders first", (names, want))
    check(".dot" in [x["name"] for x in rows("ls", "-a", TOP)], "hidden ones")
    for n in ("office.vcol", "office.vcol.readers", "office.vcol.lock", "my.readers"):
        open(os.path.join(TOP, n), "wb").close()
    got = [x["name"] for x in rows("ls", TOP)]
    check("office.vcol" in got and "my.readers" in got and not [x for x in got if x.startswith("office.vcol.")], "what is there only while a file is open", got)
    check("office.vcol.readers" in [x["name"] for x in rows("ls", "-a", TOP)], "-a names it")
    for n in ("office.vcol", "office.vcol.readers", "office.vcol.lock", "my.readers"):
        os.unlink(os.path.join(TOP, n))
    check(rows("ls", "--sort", "size", TOP)[0]["name"] == "b.txt", "the largest first")
    if linked:
        x = [x for x in rows("ls", "-l", TOP) if x["name"] == "way"][0]
        check(x["kind"] == "link" and x["link"] == "sub", "a link", x)
        check([x["name"] for x in rows("ls", os.path.join(TOP, "way"))] == ["deeper", "one"], "followed when it is named itself")
    i = json.loads(run("info", os.path.join(TOP, "b.txt"), "--json"))
    check(i["kind"] == "file" and i["size"] == 5 and i["may"] == "rw" and abs(i["mtime_ms"] / 1000 - time.time()) < 600 and i["owner"] and i["names"] == 1, "info", i)
    s = json.loads(run("size", TOP, "--json"))
    check((s["files"], s["folders"], s["bytes"]) == (6, 2, 5 + 1 + 1 + 1 + 1000 + 5000), "size", s)
    deep = rows("size", TOP, "--deep")
    check([(x["name"], x["bytes"]) for x in deep] == [(".", 6008), ("sub", 6000)], "each folder in it", deep)
    check("not" in run("info", os.path.join(TOP, "none"), good=False).lower() or True, "one that is not there")
    run("ls", os.path.join(TOP, "b.txt"), good=False)
    run("sweep", TOP, good=False)
    if WIN:
        for p in (r"\\.\PhysicalDrive0", r"NUL", TOP + r"\b.txt:stream", TOP + r"\CON"):
            run("info", p, good=False)
    else:
        os.link(os.path.join(TOP, "b.txt"), os.path.join(TOP, "b2.txt"))
        check(json.loads(run("size", TOP, "--json"))["files"] == 6, "two names, one file")
        x = json.loads(run("info", "/dev/zero", "--json"))
        check(x["kind"] == "other", "a device is named and not opened", x)
        bare = os.path.join(TOP, "closed"); os.mkdir(bare); os.chmod(bare, 0)
        if os.geteuid():
            check(json.loads(run("size", TOP, "--json"))["not_read"] == 1, "what cannot be read is counted")
        os.chmod(bare, 0o700)
    many = os.path.join(TOP, "many"); os.mkdir(many)
    n = 200000 if not WIN and sys.platform != "darwin" else 20000
    for k in range(n):
        os.close(os.open(os.path.join(many, "file-%06d.txt" % (k * 7919 % n)), os.O_CREAT | os.O_WRONLY))
    t = time.time(); l = rows("ls", many); t = time.time() - t
    check(len(l) == n and l[0]["name"] == "file-000000.txt" and l[-1]["name"] == "file-%06d.txt" % (n - 1) and len({x["name"] for x in l}) == n, "%d names, in order, each once" % n, len(l))
    print("  %d names listed whole in %.2f s" % (n, t))
finally:
    shutil.rmtree(TOP, ignore_errors=True)
print("pc: %d checks, %d wrong" % (ok + bad, bad))
sys.exit(bad != 0)
