# C

The most used calls.

> **Status:** draft for version 0.0.0. More: [C and C++](../sdk/c.md), where whole tested programs stand.

## Write

| Call | Does |
|---|---|
| `w5sw_open`, `w5sw_push`, `w5sw_finish`, `w5sw_abort` | write in batches |
| `w5_append`, `w5_update`, `w5_delete_rows`, `w5_upsert` | change |
| `w5_apply` | many changes as one |
| `w5_compact` | writes changes into the columns |

## Read

| Call | Does |
|---|---|
| `w5set_open`, `w5set_close` | open, close |
| `w5set_rows`, `w5set_ncols` | how many |
| `w5set_take`, `w5set_filter`, `w5set_find_many` | single rows, tests, many keys |
| `w5scan_next`, `w5scan_seek`, `w5scan_close` | in batches |
| `w5blob_open`, `w5blob_read` | one long value in pieces |
| `w5set_open_safe` | files from strangers |

## Database

| Call | Does |
|---|---|
| `vdb_open`, `vdb_close` | open, close |
| `vdb_exec` | SQL with parameters |
| `vdb_begin`, `vdb_commit`, `vdb_rollback` | transactions |
| `vdb_backup`, `vdb_vacuum` | care |
| `vdb_result_free` | gives a result back |

## Errors

0 or a `VU_E_` code below 0, or `NULL`; the text is in `err`. `vu_error_name(rc)`, `vu_retryable(rc)`. Every handle is closed by you and used by one thread at a time.

---

[Back to the overview](README.md)
