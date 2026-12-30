# Logs, audit and measurements

See what happens, and prove it later.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

## Logs

Nothing is logged until you say so:

```bash
VCOL_LOG=info VCOL_LOG_DIR=logs vcol verify items.vcol
```

Levels are `trace`, `debug`, `info`, `warn`, `error` and `off`. Values of tables, values in commands, keys and passwords are never written. Names of files and tables are; they can be written as hashes. A log that cannot be written never stops the work: records are dropped and counted. In programs: [logging in C](../reference/c-api/logging.md) and the calls of the packages.

## Audit trail

A list of what was done, in which every line depends on the one before:

```bash
VCOL_AUDIT=audit.log VCOL_AUDIT_KEY=audit.key vcol append items.vcol more.csv
vcol audit verify audit.log --key audit.pub
```

A line that was changed, removed or added in the middle is found. With a key the trail also gets signed marks, which show when its end was cut off. Without a key somebody could write the whole trail anew.

## Crash reports

`VCOL_CRASH=stderr`, or a file, writes a short report when a program crashes in the library: which functions, no data. It stays on this computer; Vcol sends nothing anywhere.

## Measurements

`--metrics` behind any command shows how long operations took and what was read:

```text
operation         count   errors        p50        p95        p99    longest   together
open                  1        0    94.6 us    94.6 us    94.6 us    94.6 us    94.6 us
read                  4        0     5.0 us   109.6 us   109.6 us   109.6 us   132.8 us
```

Programs get the same numbers through the library.

## Keeping and removing

Old log files are compressed and removed by days, number and size: `VCOL_LOG_MAX_DAYS`, `VCOL_LOG_MAX_FILES`, `VCOL_LOG_MAX_TOTAL_MB` and [others](../reference/settings.md#environment-variables). Audit trails are never removed by Vcol.

---

[Back to the overview](README.md)
