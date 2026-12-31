# Archives

Folders as one file.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`archive`](#vcol-archive) | a whole folder as one small file, read and changed while it stays packed |

## `vcol archive`

A whole folder as one small file, read and changed while it stays packed.

```text
vcol archive FILE [WHAT ...]
```

pack FOLDER, unpack FOLDER [PATH...], list [PATH], find PATTERN, grep TEXT [PATH], cat PATH...,
put FROM [PATH], rm PATH..., mv OLD NEW, info, test, clean, repack [NEW]

```text
vcol archive docs.vcol pack docs                    every file comes back byte for byte; that is proved before the file is there
vcol archive old.vcol pack old.zip                  what is in a .zip, .tar, .tar.gz or .tar.zst
vcol archive docs.vcol cat notes/plan.md            only what it needs is unpacked
vcol archive docs.vcol find "**/*.md"              * stays in one folder, ** does not
vcol archive docs.vcol put plan.md notes/plan.md    adds or replaces; put - PATH reads standard input
vcol archive docs.vcol unpack out notes             the folder out gets notes and all in it
```

PATH is a path inside the archive, with / between its parts. What rm and put take away has left the file when the command ends;
copies and backups still have it. repack: no other program may have the file open.
--untrusted: for list, find, grep, cat, unpack, info and test of an archive from somebody else. A process that can do nothing
else unpacks it (Linux); names that lead out of the folder are refused as always.

| Option | Meaning |
|---|---|
| `--untrusted` | as a file from somebody else |
| `--depth N` | list: only N folders deep |
| `-m, --rows N` | at most N rows |
| `-i, --ignore-case` | grep: a is A (letters of ASCII) |
| `--binary` | grep: also in files that are no text |
| `--force` | unpack: replace what is there already |
| `--flat` | unpack: without the folders above each PATH |
| `--restore` | unpack: owners and attributes too, when they were kept |
| `--links-out` | unpack: links may lead out of the folder |
| `--setuid` | unpack: keep the bits setuid, setgid and sticky |
| `--owners` | pack, put, repack: keep owner and group |
| `--xattr` | the same: keep extended attributes |
| `--sha256` | the same: a SHA-256 for every file |
| `--keep-packed` | the same: do not open zip, docx, pdf, png to pack them better |
| `--lepton` | the same: JPEG files a fifth smaller, but slower to unpack |
| `--cores N` | the same: unpacking has to be fast with N cores (8) |
| `--group SIZE` | the same: at most so much together. Smaller: single files are read faster, the file is larger (16M) |
| `-j, --threads N` | at most N threads (all) |
| `--memory SIZE` | at most so much memory, like 2G (a quarter of the RAM) |

---

[Back to the overview](README.md)
