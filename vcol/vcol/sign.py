"""Detached signatures: who made this file, not only that it is intact.

The checksums inside a .vcol file (CRC-32, SHA-256 of the header) show that it was not damaged by accident. Anyone who edits a file can recompute them, so they
prove nothing about who wrote it. A signature does: it is made with a private key that only the publisher holds and checked with the public key you trust.

    vcol keygen  signing.key signing.pub          # once; keep signing.key secret, publish signing.pub (and its fingerprint)
    vcol sign    data.vcol --key signing.key      # writes data.vcol.sig
    vcol check-sig data.vcol --pubkey signing.pub  # exit status 0 only if the file is exactly what was signed

    vcol.sign.sign_file("data.vcol", "signing.key")
    blob = vcol.sign.read_verified("data.vcol", "signing.pub")       # the verified bytes; vcol.loads(blob) reads them without opening the file again

Algorithm: Ed25519 (RFC 8032) from the `cryptography` package (pip install "vcol[sign]"); the file is hashed with SHA-256 and the signature covers
    b"vcol-sig-v1\\0" + sha256(file) + len(file) as u64 little endian.
A signature covers the whole file: appending, compacting or converting changes the file, so it must be signed again. It is a separate file (`FILE.sig`, plain text),
so the .vcol format itself is unchanged and readers that ignore signatures keep working. Check the signature before you trust the file, and use `read_verified`
(or `vcol.untrusted()` with a file you copied) so that the bytes you read are the bytes you checked.
"""
import base64
import hashlib
import os
import struct

from ._files import temp_path

ALGORITHM = "ed25519"
PREFIX = b"vcol-sig-v1\0"
MAX_SIG_FILE = 4096
CHUNK = 1 << 24


class SignatureError(ValueError):
    """The signature file is malformed, belongs to another file or another key, or does not verify."""


def _crypto():
    try:
        from cryptography.exceptions import InvalidSignature
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ed25519
    except ImportError as e:
        raise ImportError('signing needs the "cryptography" package: pip install "vcol[sign]"') from e
    return InvalidSignature, serialization, ed25519


def fingerprint(public_key):
    """SHA-256 of the raw 32-byte public key, in hex: what you compare when someone gives you a key."""
    _, serialization, ed25519 = _crypto()
    if isinstance(public_key, (str, os.PathLike)):
        public_key = load_public_key(public_key)
    raw = public_key.public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    return hashlib.sha256(raw).hexdigest()


def generate_keypair(private_path, public_path, password=None):
    """Writes a new Ed25519 key pair as PEM files (the private key with mode 0600, encrypted when a password is given, never overwriting). Returns the fingerprint."""
    _, serialization, ed25519 = _crypto()
    key = ed25519.Ed25519PrivateKey.generate()
    enc = serialization.BestAvailableEncryption(password) if password else serialization.NoEncryption()
    priv = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, enc)
    pub = key.public_key().public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
    fd = os.open(os.fspath(private_path), os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0), 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(priv)
    with open(os.fspath(public_path), "xb") as f:
        f.write(pub)
    return fingerprint(key.public_key())


def load_private_key(path, password=None):
    _, serialization, ed25519 = _crypto()
    with open(os.fspath(path), "rb") as f:
        key = serialization.load_pem_private_key(f.read(), password=password)
    if not isinstance(key, ed25519.Ed25519PrivateKey):
        raise SignatureError("the key is not an Ed25519 private key")
    return key


def load_public_key(path):
    _, serialization, ed25519 = _crypto()
    with open(os.fspath(path), "rb") as f:
        key = serialization.load_pem_public_key(f.read())
    if not isinstance(key, ed25519.Ed25519PublicKey):
        raise SignatureError("the key is not an Ed25519 public key")
    return key


def _message(digest, size):
    return PREFIX + digest + struct.pack("<Q", size)


def _hash_file(path):
    h, n = hashlib.sha256(), 0
    with open(os.fspath(path), "rb") as f:
        while True:
            b = f.read(CHUNK)
            if not b:
                break
            h.update(b)
            n += len(b)
    return h.digest(), n


def _render(size, digest, fp, sig):
    return ("vcol-signature 1\nalgorithm: %s\nsize: %d\nsha256: %s\nkey: %s\nsignature: %s\n" % (ALGORITHM, size, digest.hex(), fp, base64.b64encode(sig).decode())).encode()


def _parse(text):
    if len(text) > MAX_SIG_FILE:
        raise SignatureError("signature file is too large")
    try:
        lines = text.decode("ascii").split("\n")
    except UnicodeDecodeError:
        raise SignatureError("signature file is not ASCII text")
    if lines[-1] != "" or lines[0] != "vcol-signature 1":
        raise SignatureError("not a vcol signature file (version 1)")
    fields = {}
    for ln in lines[1:-1]:
        k, sep, v = ln.partition(": ")
        if not sep or k in fields or k not in ("algorithm", "size", "sha256", "key", "signature"):
            raise SignatureError("malformed signature file")
        fields[k] = v
    if set(fields) != {"algorithm", "size", "sha256", "key", "signature"} or fields["algorithm"] != ALGORITHM:
        raise SignatureError("malformed signature file or an unsupported algorithm")
    try:
        size = int(fields["size"])
        digest = bytes.fromhex(fields["sha256"])
        sig = base64.b64decode(fields["signature"], validate=True)
    except ValueError:
        raise SignatureError("malformed signature file")
    if size < 0 or len(digest) != 32 or len(fields["key"]) != 64 or len(sig) != 64:
        raise SignatureError("malformed signature file")
    return size, digest, fields["key"], sig


def sign_bytes(data, private_key):
    """Signature file text (bytes) for `data` made with `private_key` (an Ed25519PrivateKey or a path to a PEM file)."""
    if isinstance(private_key, (str, os.PathLike)):
        private_key = load_private_key(private_key)
    digest = hashlib.sha256(data).digest()
    return _render(len(data), digest, fingerprint(private_key.public_key()), private_key.sign(_message(digest, len(data))))


def sign_file(path, private_key, sig_path=None, password=None):
    """Signs the whole file and writes `path + '.sig'` (or sig_path). Returns the signature path."""
    if isinstance(private_key, (str, os.PathLike)):
        private_key = load_private_key(private_key, password)
    digest, size = _hash_file(path)
    out = _render(size, digest, fingerprint(private_key.public_key()), private_key.sign(_message(digest, size)))
    sig_path = os.fspath(sig_path) if sig_path else os.fspath(path) + ".sig"
    tmp = temp_path(sig_path, "tmp")
    with open(tmp, "xb") as f:                                   # "x": created exclusively, an existing file or link at the name is an error
        f.write(out)
    os.replace(tmp, sig_path)
    return sig_path


def _check(digest, size, sig_text, public_key):
    InvalidSignature, _, _ = _crypto()
    if isinstance(public_key, (str, os.PathLike)):
        public_key = load_public_key(public_key)
    s_size, s_digest, s_key, sig = _parse(sig_text)
    fp = fingerprint(public_key)
    if s_key != fp:
        raise SignatureError("the signature was made with another key (%s), not %s" % (s_key, fp))
    if s_size != size or s_digest != digest:
        raise SignatureError("the file is not the one that was signed (it was changed, or this is another file)")
    try:
        public_key.verify(sig, _message(digest, size))
    except InvalidSignature:
        raise SignatureError("the signature does not verify")
    return fp


def verify_file(path, public_key, sig_path=None):
    """Raises SignatureError unless the file is exactly what `public_key`'s owner signed. Returns the key fingerprint. Reads the file once to hash it: to
    use the same bytes you verified, call read_verified instead."""
    sig_path = os.fspath(sig_path) if sig_path else os.fspath(path) + ".sig"
    with open(sig_path, "rb") as f:
        text = f.read(MAX_SIG_FILE + 1)
    digest, size = _hash_file(path)
    return _check(digest, size, text, public_key)


def read_verified(path, public_key, sig_path=None):
    """The bytes of the file, returned only if they verify: the same buffer is hashed and handed back, so the file cannot be swapped in between.
    `vcol.loads(blob)` reads single-file tables from it. The file must fit in memory."""
    sig_path = os.fspath(sig_path) if sig_path else os.fspath(path) + ".sig"
    with open(sig_path, "rb") as f:
        text = f.read(MAX_SIG_FILE + 1)
    with open(os.fspath(path), "rb") as f:
        data = f.read()
    _check(hashlib.sha256(data).digest(), len(data), text, public_key)
    return data
