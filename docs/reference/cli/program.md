# The program itself

Help and setup.

> **Status:** the text of each command is that of its built-in help in version 0.0.0 (`vcol help COMMAND`).
>
> Options that every command has: [conventions](conventions.md#options-of-every-command).

| Command | What it does |
|---|---|
| [`help`](#vcol-help) | this list, or one command |
| [`completion`](#vcol-completion) | a script that lets Tab complete commands |
| [`icon`](#vcol-icon) | the logo of Vcol as the icon of .vcol files |
| [`version`](#vcol-version) | the version of this program |
| [`settings`](#vcol-settings) | how it looks, what it logs and keeps, what it may do |
| [`setup`](#vcol-setup) | the folder `config/` with the files that you can change |

## `vcol help`

This list, or one command.

```text
vcol help [COMMAND]
```

## `vcol completion`

A script that lets Tab complete commands.

```text
vcol completion bash|zsh|fish|powershell
```

```text
bash: eval "$(vcol completion bash)"   zsh: the same with zsh
fish: vcol completion fish | source
```

PowerShell: vcol completion powershell \| Out-String \| Invoke-Expression

## `vcol icon`

The logo of Vcol as the icon of .vcol files.

```text
vcol icon [on|off|state]
```

on      files that end with .vcol get the logo as their icon: for this user, on this computer
off     takes away what "on" wrote
state   on or off

Not on macOS: there only an app can do it.

## `vcol version`

The version of this program.

```text
vcol version
```

| Option | Meaning |
|---|---|
| `--all` | also what this build can do |

## `vcol commands`

Names of your own for commands, several commands as one, and commands that are frozen. All of it stands in `commands.json`, which you can also write by hand ([its fields](../settings.md#commandsjson)).

```sh
vcol commands add show cat                          # vcol show sales.vcol
vcol commands add neat backup {1} {1}.bak --then vacuum {1}
vcol commands add --use sql today "SELECT * FROM sales WHERE day = $1"
vcol commands freeze rm --note "ask Ann"
vcol commands freeze --use sql "drop table"
vcol commands                                       # what stands in it
```

| Command | What it does |
|---|---|
| `add NAME COMMAND [WORD...] [--then COMMAND ...]` | a command of your own; options (`--use`, `--note`, `--keep-going`) stand before `NAME` |
| `remove NAME` | takes one of your own out |
| `freeze NAME`, `unfreeze NAME` | the command is refused; `"db drop"` freezes only this part of `vcol db` |
| `ask NAME`, `unask NAME` | a question comes first; `--yes` answers it |
| `defaultdeny`, `defaultallow` | only what has an entry works, or everything that is not frozen |
| `allow NAME`, `unallow NAME` | an entry for a command of Vcol, for `defaultdeny` |
| `known [USE]` | the names that Vcol has |
| `reset` | the file as Vcol came with it; the old one is kept as `commands.json.old` |

`--use` says where the command belongs:

| `--use` | You type |
|---|---|
| `vcol` (the default) | `vcol NAME ...` |
| `sql`, `doc`, `key` | `vcol sql FILE NAME VALUE...`, or `NAME VALUE...` in `vcol shell` and in texts of commands |
| `fs`, `ver`, `archive` | `vcol fs FILE NAME ...` |
| `dataset` | `vcol dataset FOLDER NAME ...` |

The steps run in order and end at the first that does not end with 0. What the steps before it did stays done.

## `vcol settings`

All settings of the program, which stand in `settings.json` ([the list of them](../settings.md#settingsjson)).

```sh
vcol settings                       # all of them, with what they are for
vcol settings log                   # those that begin with log
vcol settings --changed             # only what is not as Vcol came with it
vcol settings get log.level
vcol settings set appearance.theme dark
vcol settings set log.level info log.keepDays 90 log.parts.wal trace
vcol settings unset log.level
```

| What | Meaning |
|---|---|
| `[show] [NAME]` | all, or those that begin with NAME; `--json` for programs |
| `get NAME` | only the value |
| `set NAME VALUE ...` | one or several: all of them or none |
| `unset NAME ...` | as Vcol came with it |
| `fill` | writes those into the file that it does not have yet, after an update |
| `reset` | the file as Vcol came with it; the old one is kept as `settings.json.old` |

| Option | Meaning |
|---|---|
| `--changed` | only those that are not as Vcol came with them |
| `--names` | only their names |

What takes a protection away asks first: `permissions.confirm` to `never`, `permissions.readOnly` off, a part of `utilities` on again. In a script, say `--yes`.

## `vcol setup`

The folder `config/` with the files that you can change.

```text
vcol setup [FOLDER]
```

Makes the folder `config/` beside this program, or in `FOLDER/config`, with these files:
`settings.json` (settings of the program, see [`vcol settings`](#vcol-settings)), `addon.json` (libraries and programs that are linked, see [add-ons](../../guides/add-ons.md#addonjson)),
`commands.json` (commands under your own names, see [`vcol commands`](#vcol-commands)), `allowlist.json` and `denylist.json` (what Vcol may start, see [`vcol lists`](safety.md#vcol-lists)). A file that is there is never written over, so it can run again after every update. The installers run it.

```text
vcol setup                  beside this program
vcol setup ~/Vcol           in ~/Vcol/config
vcol setup --where          which config/ counts, and why
```

Which one counts: `VCOL_CONFIG_DIR`; else `config/` beside the program; else the folder that `vcol setup` named last; else the folder for
settings of your account. A folder counts only when it is yours and no other account can write into it. Vcol's copies of add-ons, keys and
approvals stay in the folder for settings of your account, closed to all others.

| Option | Meaning |
|---|---|
| `--where` | which config/ counts, and why |

---

[Back to the overview](README.md)
