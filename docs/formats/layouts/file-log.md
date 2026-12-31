# `.vcol.log`

What was done with one file, and how that went.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

## Diagram

```text
| 512 bytes | block | block | ..
```

## What it is for

The [history](history.md) says who changed what. The log says how it went: opened, a command ran, saved, slow (more than a second), refused, failed, each with a time and the code of the error. It is off until `vcol filelog FILE on`.

- **Never in it:** values of cells, texts of commands, passwords, keys, addresses, and the messages of errors, which can quote these.
- It is written in the background: 5 seconds after an event at the latest, at once after an error. No change waits for it, and one that cannot be written is never an error of the change. What was not written yet when a program dies is lost.
- It holds 16 MiB and 30 days; then the oldest blocks go.
- It lies in [`Config.vcol`](../config-vcol.md) as `NAME.vcol.log`. It goes along when the file gets another name; a copy begins without one. It is in a package only when that was asked for.
- An encrypted file has none, because the log beside it would not be encrypted.

## The first 512 bytes

Those of [a file beside the data](header.md#header), with these values:

| offset | size | |
|---|---|---|
| 50 | 4 | 64, 35, 255, 12 |
| 256 | 64 | own uid |
| 384 | 64 | uid of the data; zeros: the data have none |
| 448 | 8+8 | how often the file was written anew, from 1; time of the last time |
| 464 | 1 | 1: it is switched off. What is in it stays |
| 465 | 47 | 0 |

## Block

Padded with zeros to a multiple of 8. A reader refuses one with more than 1 MiB unpacked.

| offset | size | |
|---|---|---|
| 0 | 4 | `VLG1` |
| 4 | 4 | number of records, not 0 |
| 8 | 8 | number of the first record. Numbers rise by one and are never given again |
| 16 | 8+8 | time of the first and of the last record, ms since 1970 |
| 32 | 4+4 | bytes of the records; bytes as stored (zstd). Equal: not packed |
| 40 | 1+7 | levels in it, bit 1 info, 2 warning, 3 error; 0 |
| 48 | 32 | SHA-256 of the 32 bytes of the block before (for the first one: bytes 112 .. 143 of the file), bytes 0 .. 47 and the stored bytes |
| 80 | .. | the records |

A block that is wrong ends the log: what stands before it is read, and the next event writes the file anew with it. The chain shows damage. It is no protection against somebody who changes the file on purpose; the audit trail is for that.

## Record

| offset | size | |
|---|---|---|
| 0 | 4 | bytes of this record |
| 4 | 1 | 1 info, 2 warning, 3 error |
| 5 | 1 | 0 |
| 6 | 2 | 0, or the code of the error (i16) |
| 8 | 8 | time, ms since 1970 |
| 16 | .. | a JSON object: `event`, `call`, and `error`, `ms`, `rows` when there are any |

---

[Back to the overview](README.md)
