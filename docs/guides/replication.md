# Replication

Live copies of a database.

> **Status:** draft for version 0.0.0. A live copy on one computer was run for this page; copies between computers were tested by the project, on Linux.

## How it works

One file, the **primary**, is written to. **Replicas** are exact copies that follow it. They can be read, and refuse changes. A copy that was away catches up from where it was.

## Setting up a copy

On one computer, or through an SSH tunnel:

```bash
vcol replica shop.vcol init one                       # once
vcol replica shop.vcol serve /run/me/shop.sock        # until Ctrl+C
vcol replica copy.vcol follow two /run/me/shop.sock
```

Between computers with [`vcol net`](network.md):

```bash
vcol net follow host shop.vcol copy.vcol two --key me.key --server server.pub
```

`vcol replica copy.vcol status` says how far it is.

## Confirmed writes

Usually a commit does not wait for the copies, so the last moment before a loss can be missing in them. A program can ask that a commit counts only when a number of replicas has it. When they do not answer in time, the error is `unconfirmed`: **the commit is in the primary and stays there. Do not repeat it.**

## Taking over

```bash
vcol replica copy.vcol promote
```

This is a decision of a person; nothing takes over by itself. Make sure that the old primary has stopped. When it comes back, it is shut out and has to follow the new one: changes that only it had are then lost, so look at them first.

---

[Back to the overview](README.md)
