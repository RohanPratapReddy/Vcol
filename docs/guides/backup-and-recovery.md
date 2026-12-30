# Backup and recovery

Copies, damaged files and crashes.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux; the recovery after a power cut was tested by ending programs, not by cutting the power.

## Backups

```bash
vcol backup shop.vcol /backup/shop-2025-05-01.vcol
```

- The copy is one finished state. Others can go on working.
- Copy with ordinary tools only when no program has the file open, and then together with `NAME.vcol.wal`, if there is one.
- What belongs to the file goes along when you make a [package](config-and-packages.md): `vcol pkg shop.vcol`.
- A [live copy](replication.md) is not a backup: it follows mistakes as well.

Keep several backups, at least one on another device, and keep the keys and passwords of sealed files in a third place.

## Checking files

```bash
vcol verify shop.vcol                # every checksum
vcol verify big.vcol --deep          # also the files inside it
vcol sum shop.vcol                   # SHA-256, as sha256sum writes it
```

A damaged part is always noticed when it is read; `verify` reads everything, so do it for backups.

## Repair

Checksums find damage; repair bytes mend it. They have to be there **before** something happens:

```bash
vcol repair shop.vcol --protect 10 --fix      # adds 10 percent
vcol repair shop.vcol                         # later: is something damaged?
vcol repair shop.vcol --fix --backup before.vcol
```

They are made for the state of that moment. After changes, add them again. Damage beyond them cannot be mended; the other tables and parts of the file can still be read.

## After a crash

Nothing has to be done. The next program that opens the file finds the last finished state, puts confirmed commits from the `.wal` file in, and removes what was left over. **Never delete `.wal`, `.undo` or `.ckpt` files** to "clean up": they may hold your last changes.

`vcol repair FILE --rescue` lists what writes that did not finish have left.

## Practising it

A backup is good when it was opened once. Every now and then:

1. copy the backup to another computer;
2. `vcol verify` it;
3. count the rows of the most important tables;
4. note how long it took.

---

[Back to the overview](README.md)
