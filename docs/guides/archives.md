# Archives

A folder as one small file that stays packed while it is used.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

An archive is a whole folder as one small file that can be read, searched and changed while it stays packed.

## Packing

```text
$ vcol archive docs.vcol pack docs
2 files, 10 B; docs.vcol takes 19 KB
```

Every file comes back byte for byte; that is tried before the archive gets its name. Similar files are packed together, and packed files such as `.zip`, `.docx` and `.png` are opened and packed better where that can be undone exactly. Owners and other attributes are kept with `--owners` and `--xattr`.

A `.zip`, `.tar`, `.tar.gz` or `.tar.zst` of another program can stand in place of the folder:

```bash
vcol archive old.vcol pack old.zip
```

Links and names that lead out of the archive, protected entries and damaged ones are left out, and the answer names them. `.7z`, `.rar`, `.xz` and `.bz2` are not read: unpack them first.

## Reading single files

```bash
vcol archive docs.vcol list
vcol archive docs.vcol cat notes/plan.md
vcol archive docs.vcol find "**/*.md"      # * stays in one folder, ** does not
vcol archive docs.vcol grep plan
```

Only what is needed is unpacked. In SQL: `SELECT * FROM archive_find('docs.vcol', '**/*.md')`.

## Changing

```bash
vcol archive docs.vcol put plan.md notes/plan.md
vcol archive docs.vcol mv notes/plan.md old/plan.md
vcol archive docs.vcol rm old/plan.md
```

What `put` and `rm` take away has left the file when the command ends. After many changes `repack` makes it as small as a new one.

## Unpacking

```bash
vcol archive docs.vcol unpack out
vcol archive docs.vcol unpack out notes    # only this folder
```

Names that would lead out of the folder are refused, and nothing is replaced without `--force`. For archives from strangers take `--untrusted`: on Linux a process that can do nothing else unpacks them.

## Encryption

An archive is encrypted like every other file: `vcol seal docs.vcol docs.vcolx --hide`. See [Security](security.md#seals).

---

[Back to the overview](README.md)
