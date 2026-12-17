"""Detached Ed25519 signatures over a whole .vcol file: what verifies, and every way a signature can fail."""
import os
import sys
import tempfile
import unittest

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, ROOT)
import vcol  # noqa: E402
from vcol import cli, fast  # noqa: E402

try:
    from vcol import sign
    sign._crypto()
    HAVE_CRYPTO = True
except ImportError:
    HAVE_CRYPTO = False
TMP = os.environ.get("TMPDIR") or None


def rd(path):
    with open(path, "rb") as f:
        return f.read()


def wr(path, data):
    with open(path, "wb") as f:
        f.write(data)


@unittest.skipUnless(HAVE_CRYPTO and fast.available() and fast.writer_available(), "needs the cryptography package and the C extension")
class Signatures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP, ignore_cleanup_errors=True)
        d = cls.dir.name
        cls.f = os.path.join(d, "t.vcol")
        vcol.write_table({"a": np.arange(5000), "s": np.array(["x", "y"] * 2500, dtype=object)}, cls.f)
        cls.priv, cls.pub = os.path.join(d, "k.key"), os.path.join(d, "k.pub")
        cls.fp = sign.generate_keypair(cls.priv, cls.pub)
        cls.priv2, cls.pub2 = os.path.join(d, "o.key"), os.path.join(d, "o.pub")
        sign.generate_keypair(cls.priv2, cls.pub2)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def fresh(self, name):
        p = os.path.join(self.dir.name, name)
        with open(self.f, "rb") as a, open(p, "wb") as b:
            b.write(a.read())
        return p

    def test_sign_and_verify(self):
        p = self.fresh("a.vcol")
        s = sign.sign_file(p, self.priv)
        self.assertEqual(s, p + ".sig")
        self.assertEqual(sign.verify_file(p, self.pub), self.fp)
        self.assertEqual(sign.fingerprint(self.pub), self.fp)
        blob = sign.read_verified(p, self.pub)
        self.assertEqual(vcol.loads(blob)["a"].tolist(), list(range(5000)))

    def test_one_flipped_byte_fails(self):
        p = self.fresh("b.vcol")
        sign.sign_file(p, self.priv)
        for pos in (0, os.path.getsize(p) // 2, os.path.getsize(p) - 1):
            with open(p, "r+b") as f:
                f.seek(pos)
                c = f.read(1)
                f.seek(pos)
                f.write(bytes([c[0] ^ 1]))
            with self.assertRaisesRegex(sign.SignatureError, "not the one that was signed"):
                sign.verify_file(p, self.pub)
            with self.assertRaises(sign.SignatureError):
                sign.read_verified(p, self.pub)
            with open(p, "r+b") as f:
                f.seek(pos)
                f.write(c)
            sign.verify_file(p, self.pub)

    def test_appended_or_truncated_file_fails(self):
        p = self.fresh("c.vcol")
        sign.sign_file(p, self.priv)
        with open(p, "ab") as f:
            f.write(b"\0" * 8)
        with self.assertRaises(sign.SignatureError):
            sign.verify_file(p, self.pub)
        with open(p, "r+b") as f:
            f.truncate(os.path.getsize(p) - 16)
        with self.assertRaises(sign.SignatureError):
            sign.verify_file(p, self.pub)

    def test_wrong_key_fails(self):
        p = self.fresh("d.vcol")
        sign.sign_file(p, self.priv)
        with self.assertRaisesRegex(sign.SignatureError, "another key"):
            sign.verify_file(p, self.pub2)

    def test_forged_signature_with_recomputed_hash_fails(self):
        """What the file's own checksums cannot do: someone edits the file, recomputes its digest in the signature file, and keeps the old signature."""
        p = self.fresh("e.vcol")
        s = sign.sign_file(p, self.priv)
        with open(p, "r+b") as f:
            f.seek(100)
            c = f.read(1)
            f.seek(100)
            f.write(bytes([c[0] ^ 0xFF]))
        import hashlib
        data = rd(p)
        text = rd(s).decode().split("\n")
        text = [("sha256: " + hashlib.sha256(data).hexdigest()) if ln.startswith("sha256: ") else ln for ln in text]
        wr(s, "\n".join(text).encode())
        with self.assertRaisesRegex(sign.SignatureError, "does not verify"):
            sign.verify_file(p, self.pub)

    def test_signature_of_another_file_fails(self):
        p, q = self.fresh("f.vcol"), os.path.join(self.dir.name, "g.vcol")
        vcol.write_table({"a": np.arange(10)}, q)
        sign.sign_file(q, self.priv)
        os.replace(q + ".sig", p + ".sig")
        with self.assertRaises(sign.SignatureError):
            sign.verify_file(p, self.pub)

    def test_malformed_signature_files(self):
        p = self.fresh("h.vcol")
        s = sign.sign_file(p, self.priv)
        good = rd(s)
        cases = [b"", b"junk", good[:-1], good + b"extra: 1\n", good.replace(b"algorithm: ed25519", b"algorithm: rsa"), good.replace(b"size: ", b"size: -"),
                 good.replace(b"signature: ", b"signature: AAAA"), b"vcol-signature 1\n" + good.split(b"\n", 1)[1].replace(b"sha256", b"sha257"), good.replace(b"\n", b"\r\n"),
                 b"x" * 10000, good + good.split(b"\n", 1)[1]]
        for bad in cases:
            wr(s, bad)
            with self.assertRaises(sign.SignatureError, msg=bad[:40]):
                sign.verify_file(p, self.pub)

    def test_keys(self):
        p = os.path.join(self.dir.name, "pw.key")
        sign.generate_keypair(p, p + ".pub", password=b"hunter2")
        with self.assertRaises(TypeError):
            sign.load_private_key(p)                            # encrypted: needs the password
        sign.load_private_key(p, b"hunter2")
        with self.assertRaises(FileExistsError):
            sign.generate_keypair(p, p + ".x")                  # never overwrites a key
        if os.name != "nt":
            self.assertEqual(os.stat(self.priv).st_mode & 0o777, 0o600)

    def test_cli(self):
        p = self.fresh("i.vcol")
        self.assertEqual(cli.main(["sign", p, "--key", self.priv]), 0)
        self.assertEqual(cli.main(["check-sig", p, "--pubkey", self.pub]), 0)
        self.assertEqual(cli.main(["check-sig", p, "--pubkey", self.pub2]), 1)
        with open(p, "ab") as f:
            f.write(b"x")
        self.assertEqual(cli.main(["check-sig", p, "--pubkey", self.pub]), 1)


if __name__ == "__main__":
    unittest.main()
