# Safety

Check, sign, seal and repair.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`verify`](#vcol-verify) | is every byte as it was written? |
| [`repair`](#vcol-repair) | say what is damaged, and mend it with --fix |
| [`sum`](#vcol-sum) | SHA-256 of files, as sha256sum writes it |
| [`keygen`](#vcol-keygen) | a pair of keys, NAME.key and NAME.pub |
| [`sign`](#vcol-sign) | sign a file |
| [`check`](#vcol-check) | is the signature or the seal right? |
| [`seal`](#vcol-seal) | close a file so that every change is found, or encrypt it |
| [`unseal`](#vcol-unseal) | take a seal off, or decrypt |
| [`perms`](#vcol-perms) | what may be done with a file: read, append, delete .. |
| [`audit`](#vcol-audit) | is an audit trail whole and unchanged? |
| [`users`](#vcol-users) | who may sign in, in one encrypted file |
| [`lists`](#vcol-lists) | which programs Vcol may start, and which never |
| [`addon`](#vcol-addon) | decoders, finders and functions that you bring along |

## `vcol verify`

Is every byte as it was written?.

```text
vcol verify FILE...
```

| Option | Meaning |
|---|---|
| `-t, --table [DB.]TABLE` | which table of a file with several |
| `--db NAME` | which database of the file |
| `--deep` | all Vcol files in it too, in cells, archives, file systems and packages |
| `--untrusted` | as a file from somebody else |
| `--key FILE` | it must be signed with this public key |
| `--secret-file FILE` | the secret: 32 bytes, or 64 hex digits |

## `vcol repair`

Say what is damaged, and mend it with --fix.

```text
vcol repair FILE
```

| Option | Meaning |
|---|---|
| `--fix` | change the file; without it only what is wrong is said |
| `--backup FILE` | a copy before the change |
| `--protect PERCENT` | add correction data, 1 to 50 percent |
| `--rescue` | list what unfinished writes left, saved in FILE.rescue-N.vcol.part |
| `--add N` | with --rescue: append the rows of number N of that list to FILE |

## `vcol sum`

SHA-256 of files, as sha256sum writes it.

```text
vcol sum FILE...
```

| Option | Meaning |
|---|---|
| `-c, --check` | the files are lists that this command wrote: are the sums still right? |

## `vcol keygen`

A pair of keys, NAME.key and NAME.pub.

```text
vcol keygen NAME
```

| Option | Meaning |
|---|---|
| `--secret` | a secret for seal, not a pair of keys |
| `--pq` | keys for seal, check and unseal (ML-DSA and ML-KEM) |
| `--strong` | --pq: the larger ones, ML-DSA-87 and ML-KEM-1024 |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |

## `vcol sign`

Sign a file.

```text
vcol sign FILE -k KEY
```

| Option | Meaning |
|---|---|
| `-k, --key FILE` | the private key |
| `--sig FILE` | the file of the signature (FILE.sig) |
| `--inside` | the signature is in the file itself (safe files) |
| `--name NAME` | --inside: the name it is signed for |
| `--version N` | --inside: its version, or the lowest one that is good |
| `--time TIME` | --inside: when |
| `--remove` | take the signature inside away |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |

## `vcol check`

Is the signature or the seal right?.

```text
vcol check FILE -k KEY
```

It finds out what the file has. Without --key it asks for the password of a seal.
Ends with 0: right, 6: wrong or none there, 3: sealed, but the key does not fit.

| Option | Meaning |
|---|---|
| `-k, --key FILE` | the public key |
| `--sig FILE` | the file of the signature (FILE.sig) |
| `--inside` | the signature is in the file itself (safe files) |
| `--name NAME` | --inside: the name it is signed for |
| `--version N` | --inside: its version, or the lowest one that is good |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |
| `--from FILE` | an encrypted file: the public key of who must have sealed it, again for more |
| `--argon-max SIZE` | memory that a password in a file may ask for, like 2G (1G) |
| `--quick` | a seal: the proof and all tables, not the data |
| `--min-seal N` | a seal: refuse one with a lower number |
| `--remember` | a seal: from now on say when the file has none, another or an older one |
| `--forget` | end that |

## `vcol seal`

Close a file so that every change is found, or encrypt it.

```text
vcol seal FILE [NEW]
```

```text
vcol seal sales.vcol                                     asks for a password; the file stays readable by all
vcol seal sales.vcol --key me.key                        whoever has me.pub can check it, only me.key can seal it (vcol keygen me --pq)
vcol seal sales.vcol sales.vcolx --hide                  a new file, encrypted with a password
vcol seal sales.vcol sales.vcolx --hide --key me.key --to bob.pub
vcol seal sales.vcol sales.vcolx --secret-file s.secret  the older way: encrypted, with no seal inside
vcol seal sales.vcol --hide-structure                    names, types and statistics are encrypted, the values stay as they are
vcol seal sales.ptn.lku --key me.key                     a table in several files, with all of them; --hide-structure hides that of all
```

A sealed file is not changed without the key: give it to the command that changes (vcol append sales.vcol new.csv --seal-key me.key), or take the seal off with vcol unseal.
With --seal-key or --seal-password a command that reads compares everything with the seal before it uses it, and reads hidden and encrypted files too. sql, shell, db, archive and
import change a sealed file with --seal-change. A change that fails, or a crash in the middle of it, leaves the file as it was, with its old seal.

| Option | Meaning |
|---|---|
| `-k, --key FILE` | the private key, again for more; none: a password |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |
| `--note TEXT` | readable by all in the seal |
| `--name NAME` | the name it is sealed for |
| `--hide` | encrypt it into the new file |
| `--hide-structure` | encrypt names, types, statistics and dictionaries in the file itself |
| `--each` | a set (\*.ptn.lku): every file gets a proof of its own too |
| `--to FILE` | --hide, --hide-structure: the public key of who can open it, again for more; with --key |
| `--cipher NAME` | --hide: auto, aes or chacha |
| `--argon TYPE` | id (as recommended) or d |
| `--secret-file FILE` | the secret: 32 bytes, or 64 hex digits |
| `--force` | replace the file when it exists |

## `vcol unseal`

Take a seal off, or decrypt.

```text
vcol unseal FILE [NEW]
```

```text
vcol unseal sales.vcol                                   asks for the password; --key me.pub when it was sealed with a key
vcol unseal sales.vcolx sales.vcol                       with a password
vcol unseal sales.vcolx sales.vcol --key bob.key --from me.pub
```

The seal is checked before it goes, but not every byte of the data: vcol check does that.

| Option | Meaning |
|---|---|
| `-k, --key FILE` | the public key of who sealed it; for an encrypted file the private one that opens it |
| `--password` | ask for the password of the key |
| `--password-file FILE` | read the password from FILE, - is standard input |
| `--from FILE` | an encrypted file: the public key of who must have sealed it, again for more |
| `--argon-max SIZE` | memory that a password in a file may ask for, like 2G (1G) |
| `--secret-file FILE` | the secret: 32 bytes, or 64 hex digits |
| `--force` | one name: take the seal off without a proof. Two: replace the new file when it exists |

## `vcol perms`

What may be done with a file: read, append, delete ...

```text
vcol perms FILE...
```

```text
vcol perms sales.vcol                    rwacduvp: all is allowed
vcol perms sales.vcol --deny d           nothing can be deleted any more
vcol perms sales.vcol --set readonly     only reading, versions and partitions
vcol perms sales.ptn.lku --deny u        all files of a set
```

r read, w write (without it a c d u count for nothing), a append rows, c create columns, tables and entries, d delete, u update, v versions, p partitions.
They keep programs from mistakes, not people from the file: who may write it can change them. Against people: vcol seal, or the permissions of the system.

| Option | Meaning |
|---|---|
| `--allow LETTERS` | these too, like au |
| `--deny LETTERS` | these not any more, like d |
| `--set WHAT` | exactly these: letters, or all, readonly, append-only, no-delete, inbox, locked |
| `--internal on|off` | may versions be kept inside the file (--keep)? |
| `--drop-versions` | --internal off: the versions inside the file go |
| `--unsign` | a signature covers the permissions: take it off |
| `--now` | take w away although deleted values still wait to leave the file |

## `vcol audit`

Is an audit trail whole and unchanged?.

```text
vcol audit verify FILE
```

| Option | Meaning |
|---|---|
| `-k, --key FILE` | a public key; again for more |

## `vcol users`

Who may sign in, in one encrypted file.

```text
vcol users WHAT [NAME]
```

```text
vcol users init                        makes ucred.vcol in the data folder of Vcol and asks for its password (12 bytes or more), or --key NAME.key
vcol users add ann --email ann@example.org --permissions "select, insert"      asks for the password of Ann; prints the number
vcol users add bob --oauth-issuer https://accounts.example.com --oauth-subject 1234      no password
vcol users set ann --off               also --password, --permissions, --policies, --name ..
vcol users list [NAME], remove NAME, check NAME (is the password right?), rekey, path
vcol users provider NAME --oauth-issuer https://.. --client-id ID      who has an account there can sign in to vcol app with it, once it is linked
vcol users protect shop.vcol          encrypts the database where it stands: only vcol app opens it from then on, no other program and no other command (unprotect FILE)
```

--permissions: rights for all files, or on some, by whole paths, with ; between them:
"select on \\"/data/\*\\"; all on \\"/data/shop.vcol\\"; insert on \\"/data/log.vcol#main.events\\""      a folder with all in it, a file, a table (#DATABASE or #DATABASE.TABLE)
Names of tables that a user has no rights on are not shown. A program in the database never does more than the user who calls it may do. users: may change the users, also in vcol app: that is all power.

The file is decrypted only in memory. Whoever loses its password or key loses the file: there is no other way in, and no way into the databases that were protected with it. Keep a copy.

| Option | Meaning |
|---|---|
| `-k, --key FILE` | NAME.key opens the file, in place of a password |
| `--master-file FILE` | read the password of the file (or of --key) from FILE |
| `--new-key FILE` | rekey: this key from now on |
| `--new-master-file FILE` | rekey: read the new password (or that of --new-key) from FILE |
| `--name NAME` | set: another name |
| `--email ADDRESS` | e-mail address |
| `--oauth-issuer URL` | who signs the user in, https://.. |
| `--oauth-subject ID` | the number of the user there |
| `--permissions RIGHTS` | select, insert, update, delete, create, alter, drop, execute, grant, all; users; see below |
| `--net-key FILE` | NAME.pub or its fingerprint: with this key the user comes over vcol net (serve --users) |
| `--client-id ID` | provider: what it calls this program |
| `--client-secret-file FILE` | provider: read the secret that it gave to this program from FILE |
| `--policies JSON` | max\_failed, lock\_minutes, password\_days, expires\_ms, idle\_minutes, sign\_in |
| `--password` | set: ask for a new password of the user |
| `--password-file FILE` | read the password of the user from FILE |
| `--no-password` | none: only OAuth |
| `--must-change` | to be changed at the next sign-in |
| `--on` | set: the account works |
| `--off` | it does not; provider: take it away |

## `vcol lists`

Which programs Vcol may start, and which never.

```text
vcol lists [WHAT] [NAME]
```

Vcol starts no program, except what stands in `allowlist.json`; and what stands in `denylist.json` it never starts, also when the
other list has it. Both lie in `config/`, beside `addon.json` ([the files](../settings.md#allowlistjson-and-denylistjson)).

```text
vcol lists                          what may start now, and what not, and why
vcol lists allow addon:shop         into allowlist.json; asks first
vcol lists unallow browser          out of allowlist.json: blocked from now on
vcol lists deny dev:gcc --note "not here"      into denylist.json
vcol lists undeny dev:gcc           out of denylist.json; asks first
vcol lists defaultdeny              everything is blocked at once, and the lists are not even read any more
vcol lists defaultallow             the lists count again; asks first. What stands in neither stays blocked
vcol lists reset                    both lists as Vcol came with them; the old ones are kept as .old; asks first
```

`defaultdeny` also blocks the process that unpacks packed files from others. Unmounting is always possible.
The lists decide what Vcol itself starts. What a compiler or an add-on starts then is held by its locks.

| Option | Meaning |
|---|---|
| `--note TEXT` | allow, deny: why, for whoever reads the list |

## `vcol addon`

Decoders, finders and functions that you bring along.

```text
vcol addon WHAT ...
```

An add-on is a program that you bring along: it reads films, pictures, sounds or tags that Vcol has no decoder for, or finds things in
pictures. It can be written in any language and runs apart from Vcol, without network, without your files and with little memory.
Vcol ships none. Whether you may use a decoder is between you and those who made it or have patents on it.

```text
vcol addon add ./my-decoder --set 'use=video most-pixels=3840x2160'
vcol addon add ./finder --with /usr/bin/python3
vcol addon list                                     which there are, and what they may do
vcol addon table [NAME]                             each command of Vcol and what it becomes
vcol addon set NAME 'until=2027-06-30 threads=4'    other conditions, instead of those before
vcol addon on|off|remove|test NAME
vcol addon run NAME video.frames film.mp4 --to 2    one command by hand, as a query would use it
vcol addon unlink NAME                              out of addon.json and of Vcol
vcol addon functions [NAME]                         functions for formulas and SQL, such as SHOP.PRICE
vcol addon try SHOP.PRICE 100 0.2                   calls one by hand, with values read as its inputs say (-- before -1)
vcol addon sync [NAME]                              after you changed config/addon.json by hand: checks it and asks
vcol addon attach shop python ./pricing java ./tax.jar   libraries as add-ons shop-python, shop-java: SHOP.NET(..) in formulas
vcol addon allow shop.vcol shop [--off]             what is stored in this file (views, pages) may call SHOP..; --off takes it back
vcol addon attach shop cpp ./libpricing --words pricing.json   C, C++ and Rust always need words; built with your compiler (vcol dev)
vcol addon look shop-python                         what its host found: ready, needs a word, not possible, and why
```

Languages: python, javascript, typescript, java, kotlin, ruby, c, cpp, rust. Vcol brings a small host for each, not the language, and
installs nothing: pip, npm, gem or cargo are yours to run, before. Finding the functions loads the library behind the locks.

All of them stand in `config/addon.json` (`vcol setup --where` says which one), which you may also change by hand. What you delete
there or switch off with `"on": false` does not start any more, at once. What you write there yourself starts only after `vcol addon sync`.

Conditions. When: when=query\|any until=DATE hours=08-18 days=mon-fri. Where: where=cli,program,server in=FOLDER for-users=NAME on=linux.
What: use=video,picture,sound,tags,detection utilities=.. codecs=.. How much: most-pixels=WxH longest=SECONDS memory=MIB seconds=N
processes=N threads=N per-hour=N. threads=1 for a decoder that can use only one: long films are then read by several processes.
ask=yes: it asks each time. keep=yes: it stays ready for the next file.
devices=gpu,npu: it may use the graphics card or a chip for networks, which makes decoding and detection faster but lets it reach the driver.
locks=all-but-files,network,programs,memory: locks that may be missing. You are asked twice for the last two.

| Option | Meaning |
|---|---|
| `--with PROGRAM` | add: the interpreter that runs the wrapper, like /usr/bin/python3 |
| `--set CONDITIONS` | add: when, where and how it may be used, like 'until=2027-06-30 use=video'; again for more |
| `--off` | add: register it, but do not switch it on; allow: take it back |
| `--words FILE` | attach: what the functions of a library take and give (JSON), for C, C++, Rust, or where types are missing |
| `--show` | run: only the command that it would become |
| `--from SECONDS` | run: from here |
| `--to SECONDS` | run: up to here |
| `--size WxH` | run --show: the size that is asked for |

---

[Back to the overview](README.md)
