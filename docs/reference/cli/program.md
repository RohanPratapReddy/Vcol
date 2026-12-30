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

---

[Back to the overview](README.md)
