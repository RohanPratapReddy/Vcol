# `.vcolx`: encrypted files

Files that only the holder of a key can open.

> **Status:** draft.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 50 with bits 0 and 1; `VCOLSEAL` at byte 256 |
| commands | `vcol seal FILE NEW --hide`, `vcol unseal` |
| safe to delete | no: these are the data |


## Purpose

Any Vcol file, encrypted as a whole. Without a key nobody sees names, types, values or the number of rows. The size of the file and its permissions can be read.

```sh
vcol seal sales.vcol sales.vcolx --hide                               # with a password
vcol seal sales.vcol sales.vcolx --hide --key me.key --to bob.pub     # for somebody
```

A program that has the key reads it like any other file; nothing is decrypted to the disk.

## Order in the file

```text
| prefix 256 | head: salt, key check, slots | frame | tag | frame | tag | .. | last frame | tag |
```

## Keys

The file is encrypted with a random secret of 32 bytes. Each *slot* in the head gives this secret to somebody:

| slot | opens with | method |
|---|---|---|
| password | a password | Argon2 |
| public key | the private key | ML-KEM-768 or ML-KEM-1024 |

There are 1 to 8 slots. There is no other way in: who loses key and password loses the data.

An older form, version 1, has no slots: the secret itself is the key (`--secret-file`).

## Chunks

The content is cut into frames of 64 KiB. Each one is encrypted with ChaCha20-Poly1305 or AES-256-GCM and has a tag, so a change is found before a byte of the frame is used. The last frame is marked, so a file that was cut off is found too. For every 64 GiB there is a new key.

An encrypted file is never changed in place. Every change writes a new file with a new secret.

## Checking

Inside is a [sealed](signatures-and-seals.md#seals) file. So besides being unreadable it says who made it, if a key was used. Bytes: [Encrypted files, version 2](layouts/seals.md#encrypted-files-version-2).

## Encrypted where it stands

A database that is protected with the [users file](users.md) stays a `.vcol` in name but begins with `VCOLPROT`. It is encrypted with AES-256-XTS in pieces of 512 bytes, so it can be changed in place. This hides the contents, as the encryption of a disk does. It does not find changes made by somebody else.

---

[Back to the overview](README.md)
