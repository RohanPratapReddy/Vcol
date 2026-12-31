# Signatures, seals and encryption

Bytes of the proofs and of encrypted files.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

Overviews for users: [proofs and keys](../signatures-and-seals.md) and [encrypted files](../vcolx.md). The signature of a file in a file of its own (`.sig`) is a text, described under [proofs and keys](../signatures-and-seals.md#signature-files).

## Diagram

```text
| content | signature SIG5 | seal area .. SEL5 | repair bytes FEC5 |          behind any content
| prefix 256 | head | frame | tag | frame | tag | ..                           .vcolx
```

## Signatures

Ed25519 (RFC 8032). The identity of a key is the SHA-256 of its 32 raw bytes, as in the detached files.

**Detached, version 1:** unchanged (`vcol-signature 1`, over the SHA-256 and length of the whole file). A safe reader MUST compute the hash from its private copy, so it works in whole mode only.

### Block `SIG5`

Starts right behind the image, whose length is a multiple of 8.

| offset | size | field |
|---|---|---|
| 0 | 4 | `SIG5` |
| 4 | 2+2 | version 1; number of signatures `n` (1..8) |
| 8 | 8 | length of the image |
| 16 | 4+4 | length `A` of the attributes; 0 |
| 24 | `up(A, 8)` | attributes, then zeros |
| | 104 each | key identity (32), signature (64), algorithm u16 = 1, 6 zero bytes; key identities rising, none twice |
| | 8+4+4+8 | end: length of the whole block, CRC-32 of the block up to this field, 0, `5GIS5GIS` |

*Attributes:* lines `name=value` + newline, in rising order of the names, none twice. Names now: `file`, `time` (`YYYY-MM-DDTHH:MM:SSZ`), `version`. Values are UTF-8 without control characters. A reader hands unknown names to the caller.

*Signed message,* 152 bytes:

    "vcol-sig-v3" 00            12
    algorithm u16 = 1, u16 = 0   4
    length of the image u64      8
    D                           32    the SHA-256 of the header (Header): bytes 0 .. H of the image, with size, digest, repair bytes and salt as zero
    SHA-256 of the attributes   32
    identity of the key         32
    SHA-256 of the footer       32    the 72 bytes

`D` binds the version, the kind, the permissions, the types, the id, and the digests of header, metadata and all data. The first digests lead on to the master table and `vcol.hashes`, and so to every group.

*Checking.* Take the signatures whose key the caller trusts. None: refuse [BadSignature]. Every one of these MUST be right; signatures of other keys are reported as unknown and are never a reason to trust the file. A reader MUST refuse a signature whose number `S` is not below the group order. Then the digests MUST be compared with the bytes ([What must be checked before use](safe-class.md#what-must-be-checked-before-use)).

An attribute the caller asks for (`file`, lowest `version`) MUST be there and fit. Versions are whole numbers without leading zeros.

## Encrypted files, version 1

A wrapper around any file of this specification; the name ends in `.vcolx`. It begins with a prefix of 256 bytes ([Header](header.md#header); bits 0-1 of byte 50 are 3; permissions of the file inside, size of this file). Offsets below count from byte 256.

| offset | size | field |
|---|---|---|
| 0 | 8 | `VCOLSEAL` |
| 8 | 2+1+1 | version 1 (version 2: [Encrypted files, version 2](#encrypted-files-version-2)); cipher 1 (ChaCha20-Poly1305, RFC 8439); `k` = 16, frames of `2^k` bytes |
| 12 | 4 | 0 |
| 16 | 32 | salt, random, new for every file written |
| 48 | 32 | key check |
| 80 | | frames: `2^k` bytes of the file encrypted, then the tag (16); the last MAY be shorter, never empty |

    key of the file = HKDF-SHA256(secret of 32 bytes, salt, "vcol-seal-v1 data", 32)
    key check       = HKDF-SHA256(secret of 32 bytes, salt, "vcol-seal-v1 check", 32)
    nonce           = frame number u64, 1 for the last frame else 0 (u8), 3 zero bytes
    extra data      = bytes 0 .. 336 of the file: prefix (size and places of repair bytes as they stand) and head

At open a reader compares the key check, then decrypts the last frame, which proves the length. It hands out nothing from a frame whose tag is wrong [AeadError].

A wrapper is never changed in place: writing a frame again under the same key would use a nonce twice. Every change writes a new file with a new salt.

## Seals

A seal proves who closed a file, and finds every change after that, also one by somebody who computes all checksums again. It goes behind any content: an image, a container (15), a database file or an archive (20), and behind the files of a set of partitions. Level 1 hides nothing. Level 2 encrypts the structure in its place ([Hidden structure](#hidden-structure)). Level 3 is a file of level 1 inside `.vcolx` version 2 ([Encrypted files, version 2](#encrypted-files-version-2)).

### Place

    content | SIG5 (optional) | seal area | FEC5 (optional)
    seal area = HID5 (level 2) | SPG5 pages | SEL5

In a sealed file a second seal is written behind the first, and its area begins where the first one began. What lies in the area and is not named by the index means nothing.

### `SEL5` and the statement

| offset | size | field |
|---|---|---|
| 0 | 4 | `SEL5` |
| 4 | 2+1+1 | version 1; number of proofs (0..8); number of key slots (0..8) |
| 8 | 256 | statement |
| 264 | 4+4+4+4 | bytes of attributes, slots, proofs, root page |
| 280 | | attributes, slots, proofs, root page, each padded with zeros to 8 |
| | 8+4+4+8 | length of the whole seal area u64; CRC-32 of `SEL5` up to this field; length of `SEL5` u32; `5LES5LES` |

Attributes: lines `name=value`, rising, as in [Block `SIG5`](#block-sig5); known are `file`, `note`, `to` (fingerprints of the receivers, with commas). At most 4 KiB. Slots and proofs: at most 64 KiB each. All of `SEL5`: at most 256 KiB.

The statement is what is proven:

| offset | size | field |
|---|---|---|
| 0 | 16 | `vcol-seal-v1`, 4 zero bytes |
| 16 | 1+1+2+4 | kind (1 image, 2 container, 3 database or archive, 4 lookup file); flags (1 structure hidden, 2 proven by its set); 0; 0 |
| 24 | 8 | seal number: 1, then one more with every new seal |
| 32 | 8 | time, i64, ms since 1970, as the sealing computer says |
| 40 | 8 | end of what is sealed = start of the seal area |
| 48 | 16 | seal id: random at the first seal, kept afterwards |
| 64 | 32 | SHA-256 of the last 72 bytes of image, container or database |
| 96 | 32 | SHA-256 of the root page of the index |
| 128 | 32 | SHA-256 of the `SIG5` block, or zeros |
| 160 | 32 | SHA-256 of the key slots, or zeros |
| 192 | 32 | SHA-256 of the attributes |
| 224 | 32 | partition id, or zeros |

Flag 1 goes with kinds 1 to 3. Kind 4 is only in lookup files ([Sets of partitions](#sets-of-partitions)).

### The index

The index names every byte of the content (without `SIG5`) in pieces of exactly 1 MiB, the last one shorter, whatever the content is. Pages of at most 64 entries, at most 6 levels:

| offset | size | field |
|---|---|---|
| 0 | 4+2+2 | `SPG5`; version 1; entries (1..64) |
| 8 | 64 each | offset u64, length u64, kind u32, 0 u32, `more` u64, SHA-256 (32); offsets rise |

| kind | names | `more` |
|---|---|---|
| 0 | a lower page of this index; all entries of its parent are of kind 0 | offset of the first piece below it |
| 2 | a piece of the content | 0 |
| 4 | `HID5`: the last entry, only when the structure is hidden | 0 |

Kinds 1 and 3 are not used. Pages and `HID5` lie between the content and `SEL5`. The pieces MUST cover the content without gap or overlap. The root page stands inside `SEL5`.

**The first piece** is hashed with some fields of the prefix as zero, because they change without a new seal: size (88..95), digest of the header (112..143), places of the repair bytes (208..255), and the salt (256..287) when there is one. This holds only when the content begins with a prefix, and also with a hidden structure; all other pieces are hashed as they stand on the disk.

### Slots and keys

`S` is a secret of 32 bytes, new with every seal. A slot gives it to somebody:

| slot | size | fields |
|---|---|---|
| password | 88 | kind u16 = 1; 1 Argon2d or 2 Argon2id; 0x13; 0 u32; memory in KiB u32; passes u32; lanes u32; 0 u32; salt (16); `S` encrypted (32 + 16) |
| ML-KEM | 1,176 or 1,656 | kind u16 = 2 (ML-KEM-768) or 3 (ML-KEM-1024); 0 u16; 0 u32; fingerprint of the receiver (32); ciphertext (1,088 or 1,568); `S` encrypted (48) |

`S` is encrypted with ChaCha20-Poly1305, nonce zero, extra data the first 40 bytes of the slot; the key is `Argon2(password, salt)`, or `HKDF-SHA256(shared secret, SHA-256(ciphertext), "vcol-seal-v1 kem" | fingerprint)`. A reader has limits for the cost of Argon2: 1 GiB of memory, 10 passes, 16 lanes, 4 GiB for memory times passes, unless the caller sets others.

Whoever opens a slot with a private key MUST be named in the attribute `to`; else somebody has passed the file on.

### Proofs

`algorithm u16, 0 u16, length u32, key identity (32), bytes, padding to 8`

| algorithm | | bytes |
|---|---|---|
| 1 | HMAC-SHA256 with the key from the password; identity zero | 32 |
| 2 | ML-DSA-65 (FIPS 204), with the context `vcol-seal-v1` | 3,309 |
| 3 | ML-DSA-87, the same | 4,627 |

- ML-DSA signs the 256 bytes themselves, in the form with fresh random numbers.
- Several people can sign: up to 8 proofs. A reader takes those whose key the caller trusts; **every one of these must be right**. Unknown keys are reported, never trusted.
- An unknown algorithm number counts as an unknown key.
- A new seal after a change drops the proofs of others: they have not seen the change.

- The key of algorithm 1 is `HKDF-SHA256(S, seal id, "vcol-seal-v1 mac")`. this cap is reached there is an ML-KEM slot, algorithm 1 MUST NOT be accepted: everybody could have made it.

### Hidden structure

`HID5`, in the seal area:

| offset | size | field |
|---|---|---|
| 0 | 4+2+2 | `HID5`; version 1, or 2 when the file has an identity; 0 |
| 8 | 4+4+8 | number of regions; 0; 0 |
| 24 | 32 | salt, new with every writing |
| 56 | 32 each | offset u64, length u64, tag (16) |

    key   = HKDF-SHA256(S, salt, "vcol-seal-v1 structure")          ChaCha20-Poly1305
    nonce = number of the region u64, 4 zero bytes
    extra = number u64, offset u64, length u64 of the region | SHA-256 of the header as the prefix has it, which covers 0 .. 256, 320 or 384

Behind the list stand 272 bytes, encrypted as one more region: bytes 0 .. 256 of the prefix as they were, and the tag. Version 2: 400 bytes, for bytes 0 .. 384; outside stands another uid, because the first hash says something about the content. Regions rise, do not overlap, begin at 256 or later (320 with salt and id, 384 with an identity), and each lies inside one piece of 1 MiB; a longer stretch is cut there. They keep their places and lengths. A reader compares the piece first and decrypts after that, in memory only.

Hidden are header (from byte 256; with salt and id from 320, with an identity from 384), metadata, tables of the partitions, models, programs, footers, and in containers and databases every list, page and head. The chunks are **not** encrypted: raw text in them can be read.

### Encrypted files, version 2

| offset | size | field |
|---|---|---|
| 0 | 8 | `VCOLSEAL` |
| 8 | 2+1+1 | version **2**; cipher: 1 ChaCha20-Poly1305, 2 AES-256-GCM; `k` = 16 |
| 12 | 4 | length `L` of this head, multiple of 8, at most 16 KiB |
| 16 | 32+32 | salt; key check, as in version 1 |
| 80 | 4+4 | number of slots (1..8); 0 |
| 88 | | slots, as in [Slots and keys](#slots-and-keys) |
| L | | frames of 65,536 bytes and a tag of 16, as in version 1; keys, nonces and extra data: below |

Every 2^20 frames (64 GiB) there is a new key, for both ciphers:

    prk   = HKDF-Extract(salt of the head, S)
    key j = HKDF-Expand(prk, "vcol-seal-v2 data" | cipher u8 | j u64, 32)          j = frame number / 2^20
    nonce = frame number u64 | 1 for the last frame, else 0 | 3 zero bytes
    extra = SHA-256(prefix | head, bytes 0 .. 256 + L of the file)

Inside is a file of level 1. The slots inside MUST be those outside.

### Sets of partitions

The seal of a set is a record of the log of the lookup file: section 0, "what" 4, row 0, alone in its record, and it counts only as the last record. Its bytes are those of `SEL5` without the last 24; in place of the root page stands the list of files, 40 bytes each: number of the file u64, SHA-256 of its statement. In the statement (kind 4, flags 0, or 1 when the structure is hidden):

| offset | value |
|---|---|
| 40 | offset of this record |
| 64 | SHA-256 chained over the records before it, without their repair bytes: `h = SHA-256(h \| record)`, from 32 zero bytes |
| 96 | SHA-256 of the base, as in its header |
| 128 | SHA-256 of the list of files |
| 224 | id of the set (16), state before this record u64, 0 u64 |

Every file of the set has a seal with flag 2 and no proof of its own (unless it was sealed with `--each`): it is proven when the SHA-256 of its statement is in the list.

**Hidden structure (level 2).** Every file has flags 3 and `HID5` ([Hidden structure](#hidden-structure)), whose regions begin at 120 or later, and no slots of its own: one secret `S` opens all of them. The lookup file is a `.vcolx` of version 2 ([Encrypted files, version 2](#encrypted-files-version-2)), under its old name, with the same `S`; its content is the lookup file as above, whose last record is the seal. The slots in the statement MUST be those in the head of the `.vcolx`. A reader refuses a set in which only a part is hidden. Partition id and salt of each file stay readable.

### Checking

1. Lengths and CRC of `SEL5`; then the slots and their limits; then the proofs. A proof by a key that the caller trusts MUST be right; one by another key is reported and proves nothing.
2. Attributes, slots, root page, last 72 bytes of the content and `SIG5` against the statement; then all pages of the index.
3. A piece of 1 MiB is compared before the first byte of it is used, decrypted after that, and never written to the disk.
4. A partition id in the statement MUST be the one in the header.

Without a key all of this but the proof can be done. Then damage is found, not a forger, and a reader MUST say "not checked by anybody".

### Seals and `open_safe`

The checker in Rust does [Checking](#checking) itself, before any other code gets a byte, for every kind of content and every level, also for one file of a sealed set (it then reads the lookup file too).

A right seal says who made a file, **not** that it is harmless. So a file that is not in the safe class (2) stays refused, unless the caller says that whoever sealed it is trusted with what is in it (`trust_sealed`, `--seal-trust`; a key or password is needed). Then the checker compares and decrypts every byte, and the ordinary readers decode it. This is one way for archives, and for containers and databases that do not fit [Files with more than one image](safe-class.md#files-with-more-than-one-image); the other is the locked process named there.

A safe file without `vcol.hashes` can be read in parts when its seal is proven, for the pieces are compared.

### Changing

A sealed file is changed only by a program that has the key. It is changed in its place. Before a byte is overwritten or cut off, the old one goes to `<file>.undo`; taking that file away completes the change. If it is still there and nobody holds its lock, the next writer puts everything back, and the file has its old seal again. A reader of another process that finds such a file reads the old bytes out of it, also after a crash and without a key.

---

[Back to the overview](README.md)
