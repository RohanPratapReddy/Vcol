# Databases

Create, serve and maintain.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`init`](#vcol-init) | a new database file, or one out of a plain file |
| [`db`](#vcol-db) | the databases of a file |
| [`backup`](#vcol-backup) | a copy while others work with it |
| [`vacuum`](#vcol-vacuum) | give free space back |
| [`work`](#vcol-work) | many tasks at once, each line one as JSON |
| [`checkpoint`](#vcol-checkpoint) | what is in the WAL goes into the file |
| [`rules`](#vcol-rules) | show or replace the rules of a table: keys, checks, defaults |
| [`note`](#vcol-note) | what is kept beside the file about a table or the database |
| [`dataset`](#vcol-dataset) | a folder of files as one table with its states |
| [`app`](#vcol-app) | the files of these folders in a browser on this computer |
| [`fs`](#vcol-fs) | folders and files inside one file, with rights and versions |
| [`mount`](#vcol-mount) | such a file as a folder or drive of this computer |
| [`unmount`](#vcol-unmount) | ends that |
| [`mounts`](#vcol-mounts) | what is mounted |
| [`net`](#vcol-net) | Vcol files on another machine, encrypted |
| [`replica`](#vcol-replica) | exact copies of a database file that follow it |

## `vcol init`

A new database file, or one out of a plain file.

```text
vcol init FILE
```

| Option | Meaning |
|---|---|
| `--db NAME` | the name of its first database (main) |

## `vcol db`

The databases of a file.

```text
vcol db FILE [WHAT ...]
```

list, create NAME, drop NAME, rename NAME NEW, attach OTHER.vcol, detach NAME NEW.vcol, wal on\|off, to-plain TABLE NEW.vcol

| Option | Meaning |
|---|---|
| `--db NAME` | attach: the database of the other file; to-plain: that of the table |
| `--as NAME` | attach: under this name |
| `--copy` | detach: it stays here as well |

## `vcol backup`

A copy while others work with it.

```text
vcol backup FILE NEW
```

## `vcol vacuum`

Give free space back.

```text
vcol vacuum FILE [NEW]
```

## `vcol work`

Many tasks at once, each line one as JSON.

```text
vcol work [FILE]
```

A line: {"op":"append","path":"sales.vcol","rows":[{"id":7}]}. Without FILE they come from standard input. Every result is a line as soon as it is there.
Changes of one file are done in the order of the lines. The tasks and their options stand in workers/workport.h.

| Option | Meaning |
|---|---|
| `-j, --jobs N` | at most N at once; else as many as this computer has room for now |
| `--state` | only how many that is, as JSON |

## `vcol checkpoint`

What is in the WAL goes into the file.

```text
vcol checkpoint FILE
```

## `vcol rules`

Show or replace the rules of a table: keys, checks, defaults.

```text
vcol rules FILE [JSON]
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-f, --file FILE` | the new rules, - is standard input |

## `vcol note`

What is kept beside the file about a table or the database.

```text
vcol note FILE [JSON]
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-f, --file FILE` | the new note, - is standard input |
| `--remove` | take the note away |

## `vcol dataset`

A folder of files as one table with its states.

```text
vcol dataset FOLDER [WHAT ...]
```

list, read, add FILE..., remove FILE..., compact, vacuum, files. Files are named from FOLDER on.

```text
vcol dataset logs files -w "day >= 2026-12-01"      files below folders such as day=2026-12-30, by these names alone
vcol dataset sales read -w "price >= 10" --sort "day desc, id" --rows 20      row: its number in the whole dataset
```

| Option | Meaning |
|---|---|
| `--at STATE` | list, read: an older state |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price >= 10 and state = 'new'" |
| `--sort A,B` | in the order of these columns: "name, price desc" |
| `--skip N` | read: not the first N rows |
| `--rows N` | read: at most N rows (1000) |
| `--id NAME` | add: a delivery that counts only once |
| `--digest` | add: with the SHA-256 of the files |
| `--size BYTES` | compact: up to this size, like 256M |
| `--states N` | vacuum: keep the newest N (1) |
| `--older HOURS` | vacuum: only what was replaced that long ago (24) |
| `--dry-run` | vacuum: only say what would go |

## `vcol app`

The files of these folders in a browser on this computer.

```text
vcol app [FOLDER|FILE ...]
```

It opens the browser and shows the address, which works once, for 30 seconds, and only here. The variable BROWSER names another program.
Nobody else on the network can reach it. It ends 30 seconds after the last
page was closed (--idle N: N seconds).
When there is a file of users (vcol users), it asks for the password of that file here, and everybody who opens the page has to sign in and can do only what their permissions allow.

```text
vcol users may change them while it runs; that counts at the next question. Who does nothing for 30 minutes is signed out (policy idle_minutes).
```

| Option | Meaning |
|---|---|
| `-k, --key FILE` | NAME.key opens the file of users (vcol users), in place of its password |
| `--master-file FILE` | read the password of the file of users (or of --key) from FILE |
| `--of APP` | which app: databases (when nothing is said), hub, archive, files, versions or dataset |
| `--idle N` | seconds without a page until it ends (30) |
| `--port N` | always this port, not any free one: for a provider that has to know http://127.0.0.1:N/oauth |
| `--no-browser` | only show the address, do not open the browser |
| `--browser` | open the browser also when the output is no terminal |

## `vcol fs`

Folders and files inside one file, with rights and versions.

```text
vcol fs FILE WHAT ...
```

```text
vcol fs docs.vcol make [--mode mask16]              a new file system in a new file
vcol fs docs.vcol put notes /notes                  a file, or a folder with all in it
vcol fs docs.vcol ls /notes | stat /a | cat /a.txt | get /notes out
vcol fs docs.vcol mkdir /b | mv /a /b/a | ln /a /c | rm -r /notes
vcol fs docs.vcol chmod 640 /a | chown anna:staff /a | attr /a user.note hello
vcol fs docs.vcol keep 20 | save /a | versions /a | old /a 3 | restore /a 3 | forget /a 3
vcol fs docs.vcol user-add anna | member anna staff | users | why /a anna
vcol fs docs.vcol rule /a anna grant read,write | rules /a | rule-rm /a 40
vcol fs docs.vcol tenant acme --bytes 10G | tenants
vcol fs docs.vcol data-files 4G                     further bytes go into files of this size in docs.vcol.data
vcol fs docs.vcol log read,change,must              what goes into the audit trail (VCOL_AUDIT=FILE); must: no trail, no access. log off
vcol fs docs.vcol check | alike | join | clean      alike: what is the same in similar files is kept once. clean: gives the room back
```

chmod takes the letters of Linux (640), or three masks of 8 or 16 bits: 8:3F3131, 16:FFFF11311131.
Rights: read write append delete execute export write-acl audit read-meta write-meta lock rename discover delegate read-acl own all.

| Option | Meaning |
|---|---|
| `--user NAME` | as this user, a name or a number |
| `-r, --recursive` | rm: a folder with all that is in it |
| `-f, --force` | mv: replace what is there; get: replace a file |
| `-s, --symbolic` | ln: a link by name |
| `--mode MODE` | make: linux, mask8 or mask16 |
| `--delete` | attr, tenant, member: take it away |
| `--tenant NAME` | user-add: whose user it is |
| `--kind KIND` | user-add: user, group or role |
| `--bytes SIZE` | tenant: at most so much |
| `--entries N` | tenant: at most so many files and folders |
| `--suspend` | user, tenant: no rights until --resume |
| `--resume` | user, tenant: as before |
| `--below WHERE` | rule: this, below or both |
| `--quick` | check: without unpacking the bytes |
| `--gap SECONDS` | keep: one version at most in so many seconds (60) |

## `vcol mount`

Such a file as a folder or drive of this computer.

```text
vcol mount FILE FOLDER
```

| Option | Meaning |
|---|---|
| `--read-only` | nothing can be changed |
| `--sync` | every write is on the disk when it returns: safe and slow |
| `--allow-other` | other users of this computer get in, too, and may do all that --user may do |
| `--no-exec` | no programs are started from it |
| `--user NAME` | as this user of the file system |

## `vcol unmount`

Ends that.

```text
vcol unmount FOLDER
```

## `vcol mounts`

What is mounted.

```text
vcol mounts
```

## `vcol net`

Vcol files on another machine, encrypted.

```text
vcol net WHAT ...
```

Both sides have keys: vcol keygen NAME --pq. The server lists the fingerprints it lets in, a line for each: FINGERPRINT RIGHTS [FOLDER].
RIGHTS: r read, w change, u send files, f follow a database as a copy.

```text
vcol net serve data --key server.key --clients clients.txt --listen :8266
vcol net serve data --key server.key --users          those of vcol users; protected databases cannot be served
vcol net ls     host --key me.key --server server.pub
vcol net get    host sales.vcol                     the file comes here, or to -o FILE (net put host sales.vcol sends it)
vcol net sql    host shop.vcol "select count(*) from orders"      runs there
vcol net work   host '{"op":"append","path":"sales.vcol","rows":[{"id":7}]}'      any task of vcol work that touches files there only
vcol net follow host shop.vcol copy.vcol two        a live copy (there once: vcol replica shop.vcol init one)
vcol net cat    host sales.vcol -c id,price -n 20   its rows, without the file: only the parts that are needed come here
vcol net ping   host
```

All but serve need --key and --server. Send files (u) only to and from people whose files you would open: they are read there as your own are.
The way the two sides meet is our own and was not examined by others yet: keep it behind a VPN or a firewall when it matters.

| Option | Meaning |
|---|---|
| `--key FILE` | your private key, NAME.key |
| `--server FILE` | whom you expect there: its NAME.pub, or its fingerprint |
| `--listen ADDRESS` | serve: host:port; :8266 is every address of this machine (127.0.0.1:8266) |
| `--clients FILE` | serve: who is let in, and what they may do |
| `--users` | serve: in place of --clients the users of vcol users that have a --net-key, with their permissions |
| `--users-key FILE` | serve --users: NAME.key opens the file of users |
| `--users-master-file FILE` | serve --users: read its password (or that of --users-key) from FILE |
| `--connections N` | serve: at most so many (256) |
| `--file-size SIZE` | serve: files that are sent here are at most so large (1T) |
| `--force` | get, put: replace the file when it exists |
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `-c, --columns A,B` | only these columns |
| `-w, --where CONDITION` | only these rows: "price >= 10 and state = 'new'" |
| `-n, --rows N` | at most N rows |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |

## `vcol replica`

Exact copies of a database file that follow it.

```text
vcol replica FILE [WHAT ...]
```

status, init NODE, serve SOCKET, follow NODE SOCKET, promote, leave, wait TERM.GENERATION.TRANSACTION

```text
vcol replica shop.vcol init one                     once: this file is the one that is written to
vcol replica shop.vcol serve /run/me/shop.sock      sends it to every replica that comes, until Ctrl+C
vcol replica copy.vcol follow two /run/me/shop.sock      makes the copy and keeps it equal; it can be read, not changed
vcol replica copy.vcol promote                      when the first one is lost: this copy takes over
```

The socket is one of this machine and of this user. Between two machines ssh carries it, encrypted:
ssh -N -L /run/me/here.sock:/run/me/shop.sock other-machine
A change does not wait for the replicas: what the last moment before a loss brought may be missing in a copy.

| Option | Meaning |
|---|---|
| `--force` | promote: also a copy that was shut out because another one took over |
| `--seconds N` | wait: at most so long (30) |

---

[Back to the overview](README.md)
