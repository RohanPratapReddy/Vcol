# `ucred.vcol`: users

The encrypted table of users.

> **Status:** draft.

| | |
|---|---|
| place | the data folder of Vcol, one for each account: `~/.local/share/vcol`, on Windows `%LOCALAPPDATA%\vcol\data`, on macOS `~/Library/Application Support/vcol`; or `VCOL_DATA_DIR` |
| commands | `vcol users` |
| safe to delete | **no**: databases protected with it can never be opened again |


## Purpose

Who may sign in to `vcol app` and to the network service of this computer, and with which rights.

## Order in the file

It is a table with one row for each user, encrypted as a whole as a [`.vcolx`](vcolx.md) of version 2. For each user: number, status, name, e-mail address, account at an OAuth provider, hash of the password, fingerprint of a network key, rights, policies, times and failed sign-ins.

## Protection

- The key is a password of 12 bytes or more, or a private key of `vcol keygen NAME --pq`. Vcol keeps it nowhere, and there is no way back when it is lost.
- The file is decrypted in memory only. Every change is written at once, encrypted: a right that was taken away does not come back because a program was killed.
- An older copy that is put in its place is refused on this computer.
- After 5 wrong passwords a user is locked for 15 minutes, unless a policy says otherwise.
- `vcol users protect` encrypts databases with keys that stand only in this file. Such a database is opened by `vcol app` only, and by no other command. Keep a copy of both.

## What is never stored

- Passwords. Only an Argon2id hash is.
- Tokens of an OAuth provider. Only who the provider says it is.
- The key or password of the file itself.

The file never goes into a [`Config.vcol`](config-vcol.md) or a [package](pkg-vcol.md).

---

[Back to the overview](README.md)
