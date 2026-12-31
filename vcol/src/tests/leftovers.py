"""Temporary files of killed programs (utils/os/made.c), and the browser that vcol app opens (cmd/browse.c).   leftovers.py VCOL"""
import os
import random
import re
import subprocess
import sys
import tempfile
import time

VCOL = os.path.abspath(sys.argv[1])
WIN = os.name == "nt"
TEMP = re.compile(r"-[0-9a-f]{12,16}(\.\w+)*$")


def names(d):
    return sorted(os.listdir(d)) if os.path.isdir(d) else []


def main():
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as top:
        top = os.path.realpath(top)
        data, state = os.path.join(top, "data"), os.path.join(top, "state")
        made = os.path.join(state, "made")
        os.mkdir(data)
        os.mkdir(state, 0o700)
        env = dict(os.environ, VCOL_STATE_DIR=state, VCOL_CONFIG_DIR=state, TMPDIR=data, TMP=data, TEMP=data)
        csv, small = os.path.join(top, "in.csv"), os.path.join(top, "small.csv")
        with open(csv, "w") as f:
            f.write("id,name\n" + "".join("%d,n%d\n" % (i, i * 7919 % 100003) for i in range(300000)))
        with open(small, "w") as f:
            f.write("id,name\n1,a\n2,b\n")

        def run(*a):
            p = subprocess.run([VCOL, *a], env=env, capture_output=True, text=True)
            assert p.returncode == 0, (a, p.stderr)
            return p.stdout
        t = time.time()
        run("import", csv, os.path.join(data, "a.vcol"))
        whole = time.time() - t
        assert names(data) == ["a.vcol"] and not names(made), (names(data), names(made))

        # killed at any moment: the next program takes away what is left, and only that
        near = os.path.join(data, "mine.vcol.tmp-0123456789abcdef")
        with open(near, "w") as f:
            f.write("nobody wrote this down")
        rnd, left = random.Random(5), 0
        for k in range(40):
            p = subprocess.Popen([VCOL, "import", csv, os.path.join(data, "k%d.vcol" % k)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(rnd.random() * whole)
            p.kill()
            p.wait()
            left += any(TEMP.search(x) for x in names(data) if x != os.path.basename(near))
            if k % 4 == 3:
                run("import", small, os.path.join(data, "s%d.vcol" % k))
                assert [x for x in names(data) if TEMP.search(x)] == [os.path.basename(near)], names(data)
                assert not names(made), names(made)
        assert left, "no kill came while a file was being made"
        for x in names(data):
            if x.endswith(".vcol"):
                run("schema", os.path.join(data, x))

        # a program that still runs keeps its files
        p = subprocess.Popen([VCOL, "append", os.path.join(data, "a.vcol"), "-"], env=env, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        p.stdin.write("id,name\n1,x\n")
        p.stdin.flush()
        for _ in range(200):
            live = [x for x in names(data) if x.startswith("vcol-")]
            if live:
                break
            time.sleep(0.05)
        assert live
        run("import", small, os.path.join(data, "while.vcol"))
        assert live[0] in names(data)
        err = p.communicate("2,y\n")[1]
        assert p.returncode == 0, err
        assert live[0] not in names(data) and not names(made)

        # what a list may not do. The first line of a real one is taken from a program that was killed
        p = subprocess.Popen([VCOL, "append", os.path.join(data, "a.vcol"), "-"], env=env, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(200):
            if names(made) and [x for x in names(data) if x.startswith("vcol-")]:
                break
            time.sleep(0.05)
        p.kill()
        p.wait()
        one = os.path.join(made, names(made)[0])
        with open(one) as f:
            head = f.readline()
        word, no, boot, who = head.split()

        def lst(first, *paths, mode=0o600):
            q = os.path.join(made, "%016x" % rnd.getrandbits(64))
            with open(q, "w", newline="\n") as f:
                f.write(first + "".join(x + "\n" for x in paths))
            os.chmod(q, mode)
            return q

        def file(name):
            q = os.path.join(data, name)
            with open(q, "w") as f:
                f.write("x")
            return q
        elsewhere = file("e.vcol.new-0123456789abcdef")
        other = lst("%s %s %08x other/ffff\n" % (word, no, int(boot, 16) ^ 2), elsewhere)
        plain = file("letters.txt")
        real = lst(head, plain, "relative.vcol.new-0123456789abcdef", file("r.vcol.new-0123456789abcdef"))
        half = file("h.vcol.new-0123456789abcdef")
        cut = lst(head)
        with open(cut, "a") as f:
            f.write(half)                                            # a line that was not finished
        reboot = file("b.vcol.new-0123456789abcdef")
        before = lst("%s %s %08x %s\n" % (word, no, int(boot, 16) ^ 2, who), reboot)
        if not WIN:
            open_ = file("o.vcol.new-0123456789abcdef")
            loose = lst(head, open_, mode=0o666)
            target = file("target.txt")
            os.symlink(target, os.path.join(data, "l.vcol.new-0123456789abcdef"))
            lst(head, os.path.join(data, "l.vcol.new-0123456789abcdef"))
        run("import", small, os.path.join(data, "last.vcol"))
        there = names(data)
        assert "letters.txt" in there and os.path.basename(elsewhere) in there and os.path.basename(half) in there and os.path.basename(near) in there, there
        assert "r.vcol.new-0123456789abcdef" not in there and not [x for x in there if x.startswith("vcol-")], there
        assert os.path.exists(other) and not os.path.exists(real) and not os.path.exists(cut), names(made)
        if not who.endswith("/") or WIN:
            assert os.path.basename(reboot) not in there or WIN, there
        if not WIN:
            assert os.path.exists(open_) and os.path.exists(loose) and os.path.exists(target)
        # without a folder everything works as before
        env["VCOL_STATE_DIR"] = os.path.join(small, "no")
        run("import", small, os.path.join(data, "without.vcol"))
        print("  PASS  leftovers (%d of 40 killed programs left something)" % left)

        if not WIN:
            got, prog = os.path.join(top, "got"), os.path.join(top, "browser")
            with open(prog, "w") as f:
                f.write('#!/bin/sh\necho "$# $1" > "%s.new" && /bin/mv "%s.new" "%s"\n' % (got, got, got))
            os.chmod(prog, 0o755)
            for own, opens, a in ((prog, True, ["--browser"]), (prog, False, []), (prog, False, ["--no-browser"]), (os.path.join(top, "none"), False, ["--browser"])):
                p = subprocess.Popen([VCOL, "app", data, *a], env=dict(env, BROWSER=own), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
                url = p.stdout.readline().strip()
                for _ in range(100 if opens else 10):
                    if os.path.exists(got):
                        break
                    time.sleep(0.05)
                p.terminate()
                p.wait()
                p.stdout.close()
                assert url.startswith("http://127.0.0.1:") and os.path.exists(got) == opens, (own, a, url)
                if opens:
                    with open(got) as f:
                        assert f.read().strip() == "1 " + url
                    os.unlink(got)
            print("  PASS  browser")
            if sys.platform.startswith("linux"):         # a window of its own, else a tab that says why; a file that is named goes along
                bin_ = os.path.join(top, "bin")
                os.mkdir(bin_)
                clean = {k: x for k, x in env.items() if k not in ("BROWSER", "WSL_DISTRO_NAME")}
                clean.update(PATH=bin_, DISPLAY=":none")                      # nothing else: this computer may have a real browser
                named = os.path.join(data, "n\u00e4me.vcol")
                run("import", small, named)
                there = "-o0." + "n\u00e4me.vcol".encode().hex()
                for name, a, what, want in (("xdg-open", [], data, "%s-t"), ("xdg-open", ["--tab"], data, "%s"), ("chromium", [], data, "--app=%s"), ("chromium", [], named, "--app=%s"), ("chromium", ["--tab"], data, "%s")):
                    with open(prog) as f, open(os.path.join(bin_, name), "w") as g:
                        g.write(f.read())
                    os.chmod(os.path.join(bin_, name), 0o755)
                    p = subprocess.Popen([VCOL, "app", what, "--browser", *a], env=clean, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
                    url = p.stdout.readline().strip()
                    for _ in range(100):
                        if os.path.exists(got):
                            break
                        time.sleep(0.05)
                    p.terminate()
                    p.wait()
                    p.stdout.close()
                    with open(got) as f:
                        said = f.read().strip()
                    os.unlink(got)
                    assert said == "1 " + want % url and url.endswith(there) == (what == named), (name, a, said, url)
                print("  PASS  window")


if __name__ == "__main__":
    main()
