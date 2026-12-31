"""A file system inside one .vcol file. Only what Python needs around the call `_vcol.fs`: all options and results stand in vcol/src/backend/porting/tools/fs/fs.h."""
import json
import os

try:
    from . import _vcol
except ImportError:
    import _vcol  # type: ignore


def _call(do, data=None, **options):
    o = {k.rstrip("_"): v for k, v in options.items() if v is not None}
    o["do"] = do
    return _vcol.fs(json.dumps(o), data)


def _json(do, data=None, **options):
    out = _call(do, data, **options)
    return json.loads(out) if out else None


class FileSystem:
    """Folders and files in one file, with rights, older versions and tenants.

        FileSystem.make("docs.vcol")
        with FileSystem("docs.vcol", user="anna") as fs:
            fs.folder("/notes")
            fs.put("/notes/a.txt", b"hello")
            fs.read("/notes/a.txt")

    user: who asks, a name or a number; None: the administrator. Whoever writes this must have checked who it is: no password is asked for here.
    options: read_only, wait_ms, idle_ms, level. Calls of several threads on one FileSystem wait for each other."""

    _handle = 0

    def __init__(self, file, user=None, **options):
        self.file = os.fspath(file)
        self._handle = _json("open", file=self.file, user=user, **options)["handle"]

    @staticmethod
    def make(file, mode=None, perm=None):
        """A new one in a new file. mode: linux, mask8 or mask16: how the rights of owner, group and others are kept."""
        _call("make", file=os.fspath(file), mode=mode, perm=perm)

    @staticmethod
    def care(file, every=0, **what):
        """A task that looks after the file by itself, every so many seconds (0: once). what: alike, join, clean, check."""
        return Care(_json("care", file=os.fspath(file), every_s=int(every), **what)["care"])

    def _bytes(self, do, data=None, **options):
        if not self._handle:
            raise ValueError("the file system is closed")
        return _call(do, data, handle=self._handle, **options)

    def _ask(self, do, data=None, **options):
        out = self._bytes(do, data, **options)
        return json.loads(out) if out else None

    # entries
    def stat(self, path):
        return self._ask("stat", path=path)

    def list(self, path="/", after=None, most=None):
        """What is in a folder, by name: those behind the name `after`, `most` of them."""
        return self._ask("list", path=path, after=after, most=most)

    def folder(self, path, mode=None, perm=None):
        self._ask("folder", path=path, mode=mode, perm=perm)

    def remove(self, path, all=False):
        """all: a folder with everything that is in it."""
        self._ask("remove", path=path, all=bool(all))

    def move(self, path, to, replace=False):
        self._ask("move", path=path, to=to, replace=bool(replace))

    def link(self, path, target):
        self._ask("link", path=path, target=target)

    def name(self, path, to):
        """Another name for the same file."""
        self._ask("name", path=path, to=to)

    def time(self, path, mtime_ms):
        self._ask("time", path=path, mtime_ms=int(mtime_ms))

    # bytes
    def read(self, path, start=0, count=None):
        return self._bytes("read", path=path, start=start, count=count)

    def put(self, path, data):
        """A whole file, new or in the place of the old bytes. data: bytes, or a text."""
        self._ask("put", data.encode() if isinstance(data, str) else data, path=path)

    def write(self, path, start, data):
        self._ask("write", data.encode() if isinstance(data, str) else data, path=path, start=start)

    def cut(self, path, size):
        self._ask("cut", path=path, size=size)

    # attributes
    def attrs(self, path):
        return self._ask("attrs", path=path)

    def attr(self, path, name):
        return self._bytes("attr", path=path, name=name)

    def set_attr(self, path, name, data):
        self._ask("attr_set", data.encode() if isinstance(data, str) else data, path=path, name=name)

    def remove_attr(self, path, name):
        self._ask("attr_remove", path=path, name=name)

    # older versions
    def versions(self, path):
        return self._ask("versions", path=path)

    def keep_versions(self, most, gap_ms=None):
        """How many of each file; 0: none."""
        self._ask("versions_keep", most=most, gap_ms=gap_ms)

    def save_version(self, path):
        return self._ask("version_save", path=path)["no"]

    def read_version(self, path, no, start=0, count=None):
        return self._bytes("version_read", path=path, no=no, start=start, count=count)

    def restore_version(self, path, no):
        self._ask("version_restore", path=path, no=no)

    def drop_version(self, path, no=None):
        """None: all of them."""
        self._ask("version_drop", path=path, no=no)

    # rights
    def perm(self, path, mode, perm):
        self._ask("perm", path=path, mode=mode, perm=perm)

    def owner(self, path, owner, group=None):
        self._ask("owner", path=path, owner=owner, group=group)

    def policy(self, path, policy, own_grants=False):
        self._ask("policy", path=path, policy=policy, own_grants=bool(own_grants))

    def rules(self, path):
        return self._ask("rules", path=path)

    def add_rule(self, path, principal, effect, rights, reach=None, from_ms=None, to_ms=None):
        """effect: grant, limit or deny. rights: a list of read, write .. reach: this, below or both."""
        return self._ask("rule_add", path=path, principal=principal, effect=effect, rights=rights, reach=reach, from_ms=from_ms, to_ms=to_ms)["id"]

    def remove_rule(self, path, id):
        self._ask("rule_remove", path=path, id=id)

    def why(self, path, who=None):
        """Why somebody may do what they may do there."""
        return self._ask("why", path=path, who=who)

    # users, groups, roles, tenants: only the administrator
    def users(self):
        return self._ask("users")

    def add_user(self, name, kind=None, tenant=None, signin=None):
        return self._ask("user_add", name=name, kind=kind, tenant=tenant, signin=signin)["id"]

    def suspend_user(self, who, suspended=True):
        self._ask("user_suspend", who=who, suspended=bool(suspended))

    def members(self):
        return self._ask("members")

    def add_member(self, member, of, from_ms=None, to_ms=None):
        self._ask("member_add", member=member, of=of, from_ms=from_ms, to_ms=to_ms)

    def remove_member(self, member, of):
        self._ask("member_remove", member=member, of=of)

    def tenants(self):
        return self._ask("tenants")

    def add_tenant(self, name, bytes_most=None, entries_most=None):
        return self._ask("tenant_add", name=name, bytes_most=bytes_most, entries_most=entries_most)["id"]

    def limit_tenant(self, id, bytes_most, entries_most):
        self._ask("tenant_limits", id=id, bytes_most=bytes_most, entries_most=entries_most)

    def suspend_tenant(self, id, suspended=True):
        self._ask("tenant_suspend", id=id, suspended=bool(suspended))

    def remove_tenant(self, id):
        self._ask("tenant_remove", id=id)

    # the whole file: only the administrator
    def log(self, what=None):
        """What goes into the audit trail: a list of read, change, look, must; [] for nothing. None: what it is now."""
        return self._ask("log")["what"] if what is None else self._ask("log", what=list(what))

    def git(self, do, folder=None, **options):
        """Code in a folder of this file system, kept with the git that the user has installed: fs.git("on") once, then fs.git("make", "/code"), ("save", "/code", desk="/code", text="first"), ("log", "/code") ..
        Commands and answers: vcol/src/backend/utils/versioning/external/git/git.h. A word that Python keeps for itself is written with a _ behind it: from_="main"."""
        ask = {k.rstrip("_"): v for k, v in options.items() if v is not None}
        return self._ask("git", ask={**ask, "do": do, **({} if folder is None else {"folder": folder})})

    def code(self, do, folder=None, **options):
        """Code in a folder of this file system, with the compilers that the user has installed: fs.code("on", name="all") once, then fs.code("trust", "/code"), ("build", "/code"), ("run", "/code", args=["a"]) ..
        Commands and answers: vcol/src/backend/utils/versioning/external/code/code.h. The program vcol sets the locks: it has to be named in VCOL_BOX."""
        ask = {k.rstrip("_"): v for k, v in options.items() if v is not None}
        return self._ask("code", ask={**ask, "do": do, **({} if folder is None else {"folder": folder})})

    def data_files(self, most):
        self._ask("data_files", most=most)

    def check(self, quick=False):
        return self._ask("check", quick=bool(quick))

    def clean(self):
        return self._ask("clean")

    def join(self):
        return self._ask("join")

    def alike(self):
        return self._ask("alike")

    def close(self):
        handle, self._handle = self._handle, 0
        if handle:
            _call("close", handle=handle)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def __del__(self):
        try:
            self.close()
        except Exception:
            pass


class Care:
    """The task of FileSystem.care."""

    def __init__(self, id):
        self._id = id

    def state(self):
        return _json("care_state", care=self._id)

    def stop(self):
        """Ends it between two steps, and waits for that."""
        id, self._id = self._id, 0
        if id:
            _call("care_stop", care=id)
