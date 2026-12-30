# Troubleshooting

Find the cause from what you see.

> **Status:** draft for version 0.0.0.

Every message begins with the file and says what was wrong. All codes: [Errors](../reference/errors.md).

## A file does not open

| Message or code | Reason | What to do |
|---|---|---|
| not a vcol file | another format, or an old one from before this version | `vcol file NAME`; export old files with the program that wrote them |
| damaged | bytes have changed, or the file was cut off | compare its size with the original; [repair](backup-and-recovery.md#repair), or a backup |
| not in the safe class | `open_safe` takes only [safe files](../formats/safe-files.md) | ask for a safe file, or use `--untrusted` |
| sealed or encrypted | it needs a key or a password | [Seals](security.md#seals) |
| permission | the rights of the system, or `vcol perms` | `ls -l`, `vcol perms NAME` |
| a newer version | it was written by a newer Vcol | update |

## A file is locked

`busy` means that another program writes. Usually it is enough to wait: `wait_ms` in the packages says how long. A lock ends with its program, so `.lock` files that were left over block nobody and need not be deleted. A long transaction in another window is the most common reason.

## It is slow

See [Performance](performance.md). The three most common reasons: single rows in single commits, reading all columns, and a network drive.

## It is out of memory

A limit was reached, or the memory of the computer. Read in batches, name fewer columns, use fewer threads. `limit` errors name the limit and how to raise it. Raise limits only for files that you trust.

## Reporting a problem

Write down

1. what you did, with the whole command,
2. what happened, with the whole message,
3. what you expected,
4. `vcol version`, the system and the language.

Make a small example without private data. Then see [Support](../SUPPORT.md). Security problems are reported [privately](../SUPPORT.md#reporting-a-security-problem).

---

[Back to the overview](README.md)
