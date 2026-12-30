# `.sig`, `.lku`, `.key`, `.pub`: proofs and keys

Signatures, proofs and keys.

> **Status:** draft.

| you want | use |
|---|---|
| to show who made a file | a signature, or a seal with a key |
| to find every change, also one made on purpose | a seal |
| to hide the contents | an [encrypted file](vcolx.md) |
| to survive damage | repair bytes (`--fec`) |

A checksum alone shows only that a file agrees with itself. Anybody can work it out again after a change.

## Signature files

`vcol sign FILE --key NAME.key` writes `FILE.sig`, a short text over the whole file. It lies in the [`Config.vcol`](config-vcol.md) of the folder; `vcol config out FILE.sig` takes it out.

```text
vcol-signature 1
algorithm: ed25519
size: 1792
sha256: <64 hexadecimal digits>
key: <fingerprint: SHA-256 of the public key>
signature: <base64>
```

Any later change of the file makes it invalid. The libraries can also write the signature into the file itself, behind the data ([Block `SIG5`](layouts/seals.md#block-sig5)).

## Seals

`vcol seal FILE` closes a file. A seal stands at the end of the file and names every piece of 1 MiB with its checksum, so every change is found, and each piece is checked before it is used.

| level | command | hidden |
|---|---|---|
| 1 | `vcol seal FILE --key NAME.key` | nothing |
| 2 | with `--hide-structure` | names, types, statistics; texts in the values can still be read |
| 3 | with `--hide`, a new file `.vcolx` | everything |

With a password only those who know it can check who sealed the file. With a key everybody who has the public key can. Up to 8 people can sign one seal. A sealed file is changed only with the key; a crash in the middle leaves the old state with its old seal.

A right seal says who closed a file. It does not say that the file is harmless.

Bytes: [Signatures, seals and encryption](layouts/seals.md).

## Proof files

A `.lku` file is a *lookup file*. It is a list of the files that belong together, and no proof by itself:

| file | lists |
|---|---|
| `NAME.ptn.lku` | the [files of a partitioned table](partition-files.md) |
| `NAME.ver.lku` | the [versions beside a file](versions-beside.md) |

When a set is sealed, the seal of the set stands in its lookup file and covers all files of the set.

## Keys

`vcol keygen NAME` makes a pair and prints the fingerprint.

| | for signatures | for seals and encryption |
|---|---|---|
| made with | `vcol keygen NAME` | `vcol keygen NAME --pq` |
| method | Ed25519 | ML-DSA for proofs, ML-KEM for encryption |
| file | PEM text | text that begins with `vcol-key 1` |

- `NAME.pub` is for everybody. Compare its fingerprint some other way than with the file: a key that came with a file proves nothing.
- `NAME.key` stays with you. Give it a password, and never put it into a package or a repository.
- Keys do not expire and cannot be called back.

---

[Back to the overview](README.md)
