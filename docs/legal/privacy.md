# Privacy

What Vcol stores and sends.

> **Status:** draft for version 0.0.0.

## No reporting home

Vcol sends nothing to its authors or to anybody else: no usage, no crash reports, no question for updates. It uses the network only when you tell it to: `vcol net`, live copies, a provider for signing in that you set up. `vcol app` talks only to your own browser.

## What files contain

Besides your data, a file or package can hold

- older values, when versions are kept, and deleted values for a short time until they leave the file,
- names of columns and tables, remarks and statistics such as the smallest and largest value,
- times of changes, and the notes and authors of versions,
- the metadata of pictures and documents that you store, such as places in photographs.

`vcol pkg` says before you send it what the receiver can read besides the data.

## Logs and history

Both are off until you switch them on. The [history](../guides/history.md) holds the names of accounts and times. [Logs](../guides/monitoring.md) hold names of files and tables, never values. Crash reports stay on the computer.

## Users

The file of users holds names, e-mail addresses if you enter them, hashes of passwords and rights. It is encrypted as a whole. Whoever runs an installation is responsible for these data.

## Deleting

A deleted value cannot be read any more as soon as the command has ended, and leaves the file a little later; `vcol fold` or `vcol vacuum` does it at once. It can still be

- in versions that were kept,
- in the `.wal` until the next checkpoint,
- in copies, backups, packages and live copies,
- in snapshots of the disk, or in blocks of the disk that were not written over.

To delete for good, see to all of these.

---

[Back to the overview](README.md)
