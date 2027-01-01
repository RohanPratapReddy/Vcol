"""allowlist.json and denylist.json: which programs Vcol may start (.dmp/design/lists.md).
    python3 start_lists.py VCOL EXAMPLES     EXAMPLES: the folder with the built example `shop`"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

VCOL, EXAMPLES = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])


class Home:
    def __init__(self):
        self.dir = os.path.realpath(tempfile.mkdtemp(prefix="lists"))
        self.cfg = self.dir + "/cfg/vcol"
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("VCOL") and k != "BROWSER"}
        self.env.update(HOME=self.dir, XDG_CONFIG_HOME=self.dir + "/cfg", TMPDIR=self.dir)
        if not sys.platform.startswith("linux"):
            os.makedirs(self.cfg, mode=0o700)
            self.env["VCOL_CONFIG_DIR"] = self.cfg

    def __call__(self, *args, code=0):
        r = subprocess.run([VCOL, *args], cwd=self.dir, env=self.env, capture_output=True, text=True, timeout=60)
        assert code is None or r.returncode == code, (args, r.returncode, r.stdout, r.stderr)
        return r.stdout + r.stderr

    def state(self):
        return {e["name"]: (e["starts"], e["why"]) for e in json.loads(self("lists", "--json"))["known"]}

    def file(self, name):
        return os.path.join(self.cfg, name)

    def calls(self):
        """does the add-on work now?"""
        return "result\":120" in self("addon", "try", "SHOP.PRICE", "--", "100", "0.2", code=None).replace(" ", "")


def main():
    h = Home()
    assert all(on for on, _ in h.state().values())                    # no file yet: the lists that came with Vcol count
    h("addon", "add", EXAMPLES + "/shop", "--yes")
    assert h.calls()

    h("lists", "deny", "addon:shop", "--note", "not in this house")
    assert not h.calls() and "not in this house" in h("addon", "try", "SHOP.PRICE", "--", "100", "0.2", code=None)
    h("lists", "allow", "addon:shop", "--yes")
    assert not h.calls()                                              # denylist.json wins
    assert "asks" not in h("lists", "undeny", "addon:shop", "--yes") and h.calls()

    h("lists", "unallow", "addon:*")
    assert h.calls()                                                  # by its own name it is still there
    h("lists", "unallow", "addon:shop")
    assert not h.calls() and "vcol lists allow addon:shop" in h("addon", "try", "SHOP.PRICE", "--", "100", "0.2", code=None)
    h("lists", "allow", "addon:*", "--yes")
    assert h.calls()

    # what lets more start asks; without a terminal and without --yes the answer is no
    for w in (["allow", "browser"], ["undeny", "browser"], ["defaultallow"], ["reset"]):
        out = subprocess.run([VCOL, "lists", *w], cwd=h.dir, env=h.env, capture_output=True, stdin=subprocess.DEVNULL, timeout=60)
        assert out.returncode != 0, (w, out)
    assert h("lists", "allow", "/bin/sh", "--yes", code=None).count("nothing that Vcol can start") == 1

    # strict: at once, for everything, and the lists are not opened
    h("lists", "defaultdeny")
    assert os.path.exists(h.file("blocked")) and json.load(open(h.file("allowlist.json")))["default"] == "deny"
    assert not h.calls() and not any(on for on, _ in h.state().values())
    opened = shutil.which("strace") and subprocess.run(["strace", "-f", "-e", "trace=open,openat", VCOL, "addon", "try", "SHOP.PRICE", "--", "100", "0.2"], cwd=h.dir, env=h.env, capture_output=True, text=True, timeout=60).stderr
    if opened:
        assert "allowlist.json" not in opened and "denylist.json" not in opened, opened
    else:
        print("left out: no strace, so it was not looked at whether the lists are opened")
    h("lists", "defaultallow", "--yes")
    assert h.calls()

    # by hand: from the next start on, and taking it back by hand is not enough
    text = open(h.file("denylist.json")).read()
    os.chmod(h.file("denylist.json"), 0o600)
    open(h.file("denylist.json"), "w").write(text.replace('"default": "allow"', '"default": "deny"'))
    assert not h.calls()
    open(h.file("denylist.json"), "w").write(text)
    assert not h.calls()
    h("lists", "defaultallow", "--yes")
    assert h.calls()

    # damaged: nothing starts, nothing is written over, and reset keeps the old one
    open(h.file("allowlist.json"), "w").write("{ broken")
    assert not h.calls() and h("lists", "allow", "browser", "--yes", code=None) and open(h.file("allowlist.json")).read() == "{ broken"
    h("lists", "reset", "--yes")
    assert h.calls() and open(h.file("allowlist.json.old")).read() == "{ broken"

    # an installation: vcol setup makes both, never over what is there, and carries along what was set
    h("lists", "deny", "browser")
    h("setup", h.dir + "/inst")
    there = json.load(open(h.dir + "/inst/config/denylist.json"))
    assert [p["name"] for p in there["programs"]] == ["browser"] and os.path.exists(h.dir + "/inst/config/allowlist.json")
    assert not h.state()["browser"][0] and h.state()["box"][0]
    h("lists", "deny", "git")
    h("setup", h.dir + "/inst")
    assert len(json.load(open(h.dir + "/inst/config/denylist.json"))["programs"]) == 2

    # a program by its file: a compiler that vcol dev would look at
    gcc = shutil.which("gcc")
    if gcc:
        h("lists", "deny", gcc)
        assert "denylist.json has" in h("dev", "on", "gcc", gcc, "--yes", code=None)
        h("lists", "undeny", gcc, "--yes")
        assert "denylist.json has" not in h("dev", "on", "gcc", gcc, "--yes", code=None)
    # the locked process that unpacks files from others
    h("lists", "deny", "box")
    assert not h.state()["box"][0]
    # the browser
    assert "'browser' is not started" in browser(h)
    shutil.rmtree(h.dir)
    print("allowlist.json, denylist.json: all right")


def browser(h):
    """vcol app for a moment, with a BROWSER that leaves a mark if it is started"""
    mark, prog = h.dir + "/mark", h.dir + "/browse"
    open(prog, "w").write("#!/bin/sh\ntouch %s\n" % mark)
    os.chmod(prog, 0o700)
    os.makedirs(h.dir + "/folder", exist_ok=True)
    try:
        r = subprocess.run([VCOL, "app", "folder", "--browser"], cwd=h.dir, env=dict(h.env, BROWSER=prog), capture_output=True, text=True, timeout=4)
        out = r.stdout + r.stderr
    except subprocess.TimeoutExpired as e:
        out = ((e.stdout or b"") + (e.stderr or b"")).decode()
    assert not os.path.exists(mark), out
    return out


main()
