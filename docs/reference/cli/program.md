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

## `vcol setup`

The folder `config/` with the files that you can change.

```text
vcol setup [FOLDER]
```

Makes the folder `config/` beside this program, or in `FOLDER/config`, with these files:
`settings.json` (settings of the program), `addon.json` (libraries and programs that are linked, see [add-ons](../../guides/add-ons.md#addonjson)),
`commands.json` (short commands of your own), `allowlist.json` and `denylist.json` (what Vcol may start, see [`vcol lists`](safety.md#vcol-lists)). A file that is there is never written over, so it can run again after every update. The installers run it.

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
