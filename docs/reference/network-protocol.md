# Network protocol

What two computers say to each other.

> **Status:** draft for version 0.0.0. Written from the source of this version. Nobody outside the project has examined this protocol: put it behind a VPN or a firewall when it matters.

## Connection and keys

[`vcol net`](cli/databases.md#vcol-net) speaks a protocol of its own, `vcol-net 1`, over TCP, port 8266 unless you say otherwise. Numbers are little-endian. Browsers and database programs cannot speak it.

Both sides have a pair of long keys. The client knows the key of the server before it connects, and the server has a list of the keys that it lets in. There are no certificates and no passwords, and nobody is believed at first sight.

| Step | From | What |
|---|---|---|
| 1 | client | `VCOLNET1`, flags, 32 random bytes, an X25519 key and an ML-KEM-768 key; 1,264 bytes |
| 2 | server | `VCOLNET1`, flags, 32 random bytes, an X25519 key and an ML-KEM-768 ciphertext; 1,168 bytes |
| | | From here on everything is encrypted |
| 3 | server | Its long keys, a signature (ML-DSA-87) and a MAC over everything so far |
| 4 | client | The same of the client, sent only after step 3 was found right |

The secret of a connection comes from X25519 and ML-KEM together and is new each time, so a recording cannot be read later, not even with both key files. Then follow records of up to 64 KiB with ChaCha20-Poly1305, or AES-256-GCM when both sides want it. The number of a record is its nonce, so nothing can be left out, sent twice or in another order. After 2^20 records a new key is made from the old one.

Somebody who watches sees addresses, times and amounts, and nothing else. A stranger who connects learns the key of the server and the version.

## Messages

24 bytes: kind u32, zero u32, a number `a` u64, a length u64; then so many bytes. One question at a time, answers in order.

| Question | Asks for | Answer |
|---|---|---|
| `PING` | | `YES` |
| `LIST` | the files of a folder | `YES` with JSON |
| `STAT` | one file | `YES` with JSON |
| `READ` | bytes of a file, with its ETag | `DATA`, at most 4 MiB |
| `WORK` | a task as JSON | `YES` with its result |
| `FOLLOW` | a live copy of a database | `YES`, then the stream of replication |
| `PLAN` | what a file consists of | `YES` with a plan |
| `WANT` | some pieces of that plan | `DATA` .. `END` |
| `SEND` | to put a file there | `YES` with the pieces that are missing there |
| `APP` | the messages of the [app](app-protocol.md) | `YES` |

`WAIT` comes any number of times before an answer that takes long.

**Files are sent by plan.** The sender cuts the file where its bytes say so and names the SHA-256 of each piece. Only the pieces that the receiver does not have go over the network: not those in an older file of that name, and not those that came before a connection broke. Every piece is hashed again when it arrives, and the file gets its name when all of them are right and on the disk.

## Rights

What a client may do stands in its line of the server's list:

| Letter | Allows |
|---|---|
| `r` | list, get, and tasks that change nothing |
| `w` | tasks that change files |
| `u` | sending files |
| `f` | following a database as a live copy |
| `p` | changing, approving and running programs that are kept in the files, only together with `w` |

A folder behind the letters limits all of them to that folder. Instead of the list, the server can use the [users](../guides/security.md#users) of the installation.

## Errors

Instead of any answer `NO` can come, with a code of the [library](errors.md) and a text. When a connection breaks, reading goes on by itself, three times. Sending a file goes on where it was. A task is never sent twice: an input or output error then means that nobody knows whether it was done.

## Versions

The first 8 bytes name the version. A side that does not know it ends the connection. Kinds of messages are never used twice.

---

[Back to the overview](README.md)
