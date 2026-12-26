"""Tasks of the installed package, for real machines (Windows: the library is a DLL there): what was started is done when the program ends."""
import os
import subprocess
import sys
import tempfile

import vcol
from vcol import VColio

CHILD = """
import sys, vcol
from vcol import VColio
t = VColio(sys.argv[1])
data = {"id": [0] * 1000}
for k in range(1, 21):
    data["id"][:] = [k] * 1000                  # changed at once: every task has its own copy
    vcol.submit(t.append, data) if k % 2 else t.later.append(data)
"""


def main():
    with tempfile.TemporaryDirectory(prefix="vcol_work_") as d:
        path = os.path.join(d, "a.vcol")
        VColio.create(path, {"id": [0] * 1000})
        subprocess.run([sys.executable, "-c", CHILD, path], check=True, timeout=120)
        t = VColio(path)
        got = list(t.read_column("id"))
        assert got == [k for k in range(21) for _ in range(1000)], (len(got), got[::1000])
        t.close()

        def bad():
            raise KeyError("mine")

        f = vcol.submit(bad)
        assert isinstance(f.exception(timeout=60), KeyError)
        assert vcol.submit(sum, [1, 2, 3]).result(timeout=60) == 6
        assert vcol.work("count", path).result(timeout=60) == 21000
        assert -1 <= vcol.work_state()["card_use"] <= 100
        print("smoke_work: ok, card", vcol.work_state()["card_use"])


if __name__ == "__main__":
    main()
