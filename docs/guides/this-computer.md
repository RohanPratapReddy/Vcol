# The drives of this computer

See what is on your drives, and copy between them and Vcol files.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

Vcol asks the system for what is on a drive and reads no drive by itself. So every drive works that this computer can open: NTFS, ext4, APFS, FAT32, USB sticks and network drives. The same is in the [app](app.md) under "This computer", but only in the window of Vcol, never in a browser.

## Looking

```bash
vcol pc drives                     # drives and known folders, and what is free
vcol pc ls ~/Documents             # -a: hidden names too, -l: everything about each
vcol pc ls --sort size ~/Downloads
vcol pc info report.pdf
vcol pc size ~/Documents --deep    # how much is in each folder
```

These commands change nothing.

## Copying

```text
$ vcol pc copy papers stick
2 files copied, 8 B; 2 compared
```

The last name is the folder that the others go into. Every file is written under a name of its own, read again and compared, and only then gets its name. So a copy that is stopped leaves no half file under a real name. `--no-compare` leaves the comparing out.

What is there already stays as it is. `--there` says otherwise, for all names at once:

| `--there` | What happens to a file that is there |
|---|---|
| `leave` | it stays; this is so when nothing is said |
| `newer` | it is replaced when the other one is newer |
| `both` | the new one gets a number: `report (2).pdf` |
| `replace` | it is replaced |

Folders that are there are joined, and files in them that nobody named stay. What could not be copied is listed at the end with the reason, and the command then ends with 3.

## Into Vcol, and out of it

```text
$ vcol pc copy papers office.vcol --inside /docs
2 files copied, 13 B; 2 compared
$ vcol pc copy --from office.vcol /docs/papers back
2 files copied, 13 B; 2 compared
```

`office.vcol` is an [archive](archives.md) or a [file system](file-systems.md) that is there already. One of the two sides is always a drive.

## What does not go along

- Who owns a file: the copies are yours.
- Extra attributes, in an archive.
- Rights, on a drive that does not keep them, such as FAT32.
- Devices, pipes and sockets. Links are copied as links and never followed.

`--json` lists this for each copy under `lost`. Files that lie only in a cloud are fetched when they are copied; `--no-cloud` leaves them out.

---

[Back to the overview](README.md)
