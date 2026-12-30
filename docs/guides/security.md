# Security in practice

Which protection to use against what.

> **Status:** draft for version 0.0.0. Nobody outside the project has examined it. What was tested stands in the file SECURITY.md of the repository.

## Files from others

A file from a stranger can be built to attack the program that reads it. There are two ways:

| | Use |
|---|---|
| [Safe files](../formats/safe-files.md) | a reader in Rust checks every byte before C code sees any. Ask the sender to write with `safe=True` |
| `--untrusted`, `vcol.untrusted()` | for ordinary files: small limits, everything is verified first, no mapping |

```python
with vcol.open_safe("from_others.vcol") as t: ...
```

Commands in SQL are programs: never run those of strangers, and give values as parameters.

## Signing

A signature says who made a file. A checksum does not: everybody can make a new one.

```bash
vcol keygen signing                          # signing.key stays with you, signing.pub is for everybody
vcol sign items.vcol --key signing.key
vcol check items.vcol --key signing.pub
```

Give others the public key, or its fingerprint, by another way than the file. A change of the file needs a new signature.

## Seals

A seal closes a file: every change is found, and whoever has no key can make no change that passes.

```bash
vcol seal sales.vcol                         # asks for a password; everybody can still read it
vcol seal sales.vcol --key me.key            # made with: vcol keygen me --pq
vcol head sales.vcol --seal-key me.pub       # checked while it is read
vcol unseal sales.vcol --key me.pub
```

## Encryption

```bash
vcol seal sales.vcol sales.vcolx --hide                                  # with a password
vcol seal sales.vcol sales.vcolx --hide --key me.key --to bob.pub        # only Bob can open it
vcol head sales.vcolx --seal-password
vcol unseal sales.vcolx sales.vcol
```

Whoever loses the password or the key loses the file; there is no other way in. Commands read an encrypted file without writing its content to the disk; `unseal` writes it. The length of the file is not hidden. The methods are listed under [Cryptography](../legal/cryptography.md).

## Permissions

```bash
vcol perms sales.vcol --deny d               # nothing can be deleted any more
vcol perms sales.vcol --set append-only
```

They keep programs from mistakes. Whoever may write the file can change them.

## Users

`vcol users init` makes an encrypted file of users for this installation. [`vcol app`](app.md) then asks everybody to sign in, and [`vcol net serve --users`](network.md) lets in only them. `vcol users protect shop.vcol` encrypts a database so that only the app opens it. Passwords are kept as salted Argon2id hashes. All options: [`vcol users`](../reference/cli/safety.md#vcol-users).

## What is not covered

- Somebody who controls the computer or the account.
- Reading a file that is not encrypted: rights inside a database or a file system hold only for programs of Vcol.
- Deleted data in copies, backups, snapshots of the disk, and memory that the system has written to the disk.
- Addresses, times and sizes on the network.
- An older but genuine file in place of the newest one, unless you check its version.

Report a security problem privately, as SECURITY.md in the repository describes.

---

[Back to the overview](README.md)
