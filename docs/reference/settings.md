# Settings

Every option and environment variable.

> **Status:** draft for version 0.0.0. The list of variables was taken from the source of this version.

## Where settings come from

The first of these that says something counts:

1. an option of the call or the command;
2. a variable of the environment;
3. a setting of the file, which goes with it: [permissions](../guides/security.md#permissions), [history](../guides/history.md), [times for saving](../guides/autosave.md);
4. a setting of the account;
5. the usual value.

The library reads no configuration file except `addon.json` (below). What belongs to the data of a folder lies in its [`Config.vcol`](../formats/config-vcol.md).

## Library

The options of a write or a change are the fields of `W5Write` in C and arguments of the same name in the other languages.

| Option | Usual value | What it does |
|---|---|---|
| `level` | 3 | Effort of the compression. Higher: smaller and slower. Below 0: nothing is compressed |
| `optimize` | 0 | 1: smaller, 2: as small as possible; much slower |
| `budget` | none | Seconds in which more effort is tried; the smallest result is kept |
| `cluster_by` | none | Sorts the rows by this column, so that searches in it read less |
| `partition_rows` | 2^20 | Rows of one partition |
| `threads` | as many as useful | |
| `fec_pct` | 0 | Repair bytes, 1 to 50 percent |
| `safe`, `hashes` | off | Writes a [safe file](../formats/safe-files.md); with hashes for reading in parts |
| `versioned`, `version_label` | off | The change keeps a version inside the file |
| `keep_days` | 0 | What a change deletes can be got back for so many days |
| `purge` | auto | When deleted values leave the file |
| `permissions` | all | What may be done with a new file |
| `lepton` | off | JPEG files about a fifth smaller, slower to read |

For databases: `wait_ms`, `durability`, `read_only`, `create`, `purge_now`, `idle_ms`, `keep_days`, in C in [`VdbOpt`](c-api/databases.md).

## Program `vcol`

Every command says its options with `vcol help COMMAND`; they are listed in the [command reference](cli/README.md). These work with all commands: `--output`, `--quiet`, `--yes`, `--json`, `--csv`, `--tsv`, `--grid`, `--no-header`, `--wide`, `--color`, `--metrics`.

Settings of a database for one connection are made with SQL:

| Command | Usual value |
|---|---|
| `SET memory_limit = '1GB'` | 256MB |
| `SET statement_timeout = 5000` | 0: none; in milliseconds |
| `SHOW ALL` | lists all of them |

## Folders for settings and caches

| What | Linux | macOS | Windows | Variable |
|---|---|---|---|---|
| Settings, approvals | `~/.config/vcol` | `~/Library/Preferences/vcol` | `%APPDATA%\vcol\config` | `VCOL_CONFIG_DIR` |
| Data: users, add-ons | `~/.local/share/vcol` | `~/Library/Application Support/vcol` | `%LOCALAPPDATA%\vcol\data` | `VCOL_DATA_DIR` |
| State | `~/.local/state/vcol` | `~/Library/Application Support/vcol/state` | `%LOCALAPPDATA%\vcol\state` | `VCOL_STATE_DIR` |
| Cache | `~/.cache/vcol` | `~/Library/Caches/vcol` | `%LOCALAPPDATA%\vcol\cache` | `VCOL_CACHE_DIR` |
| Logs | `~/.local/state/vcol/logs` | `~/Library/Logs/vcol` | `%LOCALAPPDATA%\vcol\logs` | `VCOL_LOG_DIR` |
| While it runs | `$XDG_RUNTIME_DIR/vcol` | `~/Library/Application Support/vcol/run` | `%LOCALAPPDATA%\vcol\run` | `VCOL_RUN_DIR` |
| Temporary files | `$TMPDIR`, else `/var/tmp` | the same | the folder of the system | `VCOL_TMP_DIR` |

### The folder `config/`

`vcol setup` makes it, with `settings.json`, `addon.json`, `commands.json`, `allowlist.json` and `denylist.json`. Which one counts: `VCOL_CONFIG_DIR`; else `config/` beside the program, when `settings.json` is in it; else the folder that `vcol setup` named last; else the folder for settings above. A folder that is not yours, or that others can write into, is passed over. `vcol setup --where` shows which one counts and why. `settings.json` is not read yet; it is made for later.

On Linux the variables `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `XDG_STATE_HOME` and `XDG_CACHE_HOME` are followed. New folders can only be opened by the account that made them.

### allowlist.json and denylist.json

They say which programs Vcol may start. It starts nothing, except what stands in `allowlist.json`; and what stands in `denylist.json` it never starts, also when the other list has it.

```json
{
  "version": 1,
  "default": "allow",
  "programs": [
    {"name": "addon:*", "note": "only add-ons that you added and switched on, locked in"}
  ],
  "code": []
}
```

| Field | Meaning |
|---|---|
| `default` | `"allow"`: the entries count. `"deny"`, in either file: nothing starts at all. This is noted beside your keys, and from then on the lists are not even read, until `vcol lists defaultallow` |
| `programs` | `name`, and a `note` for people. In `allowlist.json` the names that `vcol lists` shows, `addon:NAME`, `dev:NAME`, `addon:*`, `dev:*`. In `denylist.json` also the whole path of a program, or the name of its file |
| `code` | which names Vcol's own source may use, and where. It is checked when Vcol is built, and does nothing while it runs |

A list that is damaged, or that other accounts can write to, blocks everything. One that is missing counts as the one built into the program. [`vcol lists`](cli/safety.md#vcol-lists) changes both.

### commands.json

Commands under your own names, and commands that are frozen. [`vcol commands`](cli/program.md#vcol-commands) shows and changes it. It is read when `vcol` starts.

```json
{
  "version": 1,
  "default": {"vcol": "allow", "sql": "allow"},
  "vcol": [
    {"name": "show", "run": ["cat"]},
    {"name": "neat", "run": [["backup", "{1}", "{1}.bak"], ["vacuum", "{1}"]], "ask": true, "note": "copy, then clean"},
    {"name": "rm", "frozen": true, "note": "ask Ann"}
  ],
  "sql": [
    {"name": "today", "run": "SELECT * FROM sales WHERE day = $1"},
    {"name": "drop table", "frozen": true}
  ]
}
```

There is one list for each use: `vcol`, `sql`, `doc`, `key`, `fs`, `dataset`, `ver`, `archive`.

| Field | Meaning |
|---|---|
| `name` | what is typed. One word for a command of your own. To freeze: also two words (`db drop`), in SQL up to four |
| `run` | what runs: a list of words, or a list of such lists for several steps. In `sql` and `doc`: a text, or a list of texts. Without `run` the entry is about the command of Vcol with this name |
| `frozen` | `true`: refused, also as a step |
| `ask` | `true`: a question comes first |
| `keep_going` | `true`: the steps behind one that failed run too |
| `note` | for people; shown with a refusal and in `vcol help` |

`default` is `"allow"` or `"deny"`, for all uses or for each. With `"deny"` only commands with an entry work.

Values: `{1}`, `{2}` are what is typed behind the name, `{2=10}` has a value when none is typed, `{*}` is all the rest. If none of these is there, what is typed goes behind the command. In SQL they are `$1`, `$2`; they are bound as values and never become a part of the command.

- A step is always a command of Vcol, never another entry and never another program.
- Your command may have the name of one of Vcol and then takes its place, also in your scripts. `help`, `version`, `setup`, `lists`, `completion` and `commands` stay as they are.
- `deleteOne`, `deleteMany` and `remove` all count as `delete`; it is the same for `insert` and `update`.
- When the file cannot be understood, or other accounts can write to it, Vcol runs only the six commands above. An entry with only `run` that is wrong does not count, and the others do.

This is about what you type in `vcol`, `vcol-query` and `vcol tui`, and about SQL, documents and keys in `vcol app`. It is no lock against people: SDKs do not read the file, programs stored in a database file are not looked into, and whoever may change the file can change it. Rights are [`vcol users`](cli/safety.md) and `GRANT`.

## Environment variables

They are read once, at the first use of the library.

| Variable | What it does |
|---|---|
| `VCOL_LIMIT_MB` | Most memory for one column that is read, in MiB (4096) |
| `VCOL_UNTRUSTED=1` | Every file is treated as one from somebody else: 256 MiB per column, no mapping, checked whole before its first value |
| `VCOL_NO_MMAP=1` | Files are read into memory and not mapped |
| `VCOL_BOX` | The program `vcol` that unpacks files from others in a locked process |
| `VCOL_THREADS` | Number of threads |
| `VCOL_KERNELS` | `plain`, `sse2`, `avx2`, `avx512` or `neon`: which versions of the fast loops are used, if the processor has them |
| `VCOL_FS_KERNELS=wide` | The wide loops for file systems, which are off |
| `VCOL_ZSTD_LIBRARY`, `VCOL_QAT_LIBRARY` | The whole path of this library, and no other is tried |
| `VCOL_UNTESTED` | `qat` or `vulkan`: allows hardware on which the project has not tested yet |
| `VCOL_AUTHOR` | Name of who makes a version |
| `VCOL_NODE_KEY` | Key of this computer in a cluster of keys |
| `VCOL_COMMANDS=plain` | A name of Vcol keeps its meaning, also when `commands.json` gives it another one. For programs that read what `vcol` writes; what is frozen stays frozen |
| `VCOL_LOG`, `VCOL_LOG_DIR` | Levels of the log, and its folder |
| `VCOL_LOG_MAX_DAYS`, `VCOL_LOG_MAX_FILES`, `VCOL_LOG_MAX_FILE_MB`, `VCOL_LOG_MAX_TOTAL_MB`, `VCOL_LOG_COMPRESS_DAYS` | How long and how much of it is kept |
| `VCOL_AUDIT`, `VCOL_AUDIT_KEY`, `VCOL_AUDIT_ACTOR` | File, key and name for the audit trail |
| `VCOL_CRASH` | A file for crash reports, or `stderr` |
| `VCOL_SOCKET`, `VCOL_LISTEN`, `VCOL_TOKEN_FILE`, `VCOL_JOBS`, `VCOL_GRACE` | For `vcol serve` in a [container](../guides/docker.md) |

---

[Back to the overview](README.md)
