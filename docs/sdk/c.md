# C and C++

The library itself.

> **Status:** draft for version 0.0.0. The programs on this page were run on Linux; the installation commands were not.

## Install

[Build and install](../getting-started/installation.md#building-from-source) the library. Then with `pkg-config`:

```bash
cc -std=gnu11 first.c $(pkg-config --cflags --libs vcol) -o first
```

With GCC and Clang take `-std=gnu11` or newer, or leave the option out. With the strict `-std=c11` the header does not compile, because it uses functions of the system that this hides.

or with CMake:

```cmake
find_package(vcol REQUIRED)
target_link_libraries(first PRIVATE vcol::vcol)
```

`vcol.h` is for tables. Other parts have headers of their own beside it, such as `db/db.h` for databases. All of them can be used from C++.

## First program

```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vcol.h>

int main(void) {
    char err[256] = "";

    /* writing: one W5In for each column */
    int64_t id[] = {1, 2, 3};
    double price[] = {3.5, 5.25, 4.0};
    const char *text = "teacoffee";                 /* all texts, one behind the other .. */
    uint64_t ends[] = {3, 9, 9};                    /* .. and where each one ends */
    uint8_t valid[] = {1, 1, 0};                    /* 0: null */
    W5In in[3];
    memset(in, 0, sizeof in);
    for (int k = 0; k < 3; k++) {
        static const char *names[] = {"id", "product", "price"};
        in[k].name = (const uint8_t *)names[k];
        in[k].name_len = (uint32_t)strlen(names[k]);
        in[k].rows = 3;
    }
    in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].values = id;
    in[1].kind = W5I_TEXT; in[1].bytes = (const uint8_t *)text; in[1].ends = ends; in[1].valid = valid;
    in[2].kind = W5I_NUMBERS; in[2].nk = 'f'; in[2].nw = 8; in[2].values = price;
    W5Write w;
    w5_write_defaults(&w);
    if (w5_write("sales.vcol", in, 3, &w, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }

    /* reading */
    W5Many *t = w5set_open("sales.vcol", 2, err, sizeof err);
    if (!t) { fprintf(stderr, "%s\n", err); return 1; }
    printf("%llu rows, %u columns\n", (unsigned long long)w5set_rows(t), w5set_ncols(t));
    int64_t col = w5set_find_col(t, (const uint8_t *)"price", 5);
    W5Val v;
    memset(&v, 0, sizeof v);
    if (col < 0 || w5set_values(t, (uint32_t)col, 0, w5set_rows(t), &v, err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        w5set_close(t);
        return 1;
    }
    for (uint64_t r = 0; r < v.rows; r++) printf("%.2f\n", ((const double *)v.data)[r]);    /* v.k is 'f', v.w is 8 */
    w5v_free(&v);

    /* searching: values as text, from .. to */
    uint64_t *rows = NULL, n = 0;
    if (!w5set_find(t, (uint32_t)col, (const uint8_t *)"4", 1, (const uint8_t *)"6", 1, &rows, &n, err, sizeof err))
        printf("%llu rows from 4 to 6\n", (unsigned long long)n);
    free(rows);
    w5set_close(t);
    return 0;
}
```

The same in C++, where only the reading is shown:

```cpp
#include <iostream>
#include <memory>
#include <vcol.h>

int main() {
    char err[256] = {};
    std::unique_ptr<W5Many, decltype(&w5set_close)> t(w5set_open("sales.vcol", 2, err, sizeof err), &w5set_close);
    if (!t) { std::cerr << err << "\n"; return 1; }
    std::cout << w5set_rows(t.get()) << " rows\n";
}
```

## Handles and memory

| You got | You give it back with |
|---|---|
| `W5Many *` from `w5set_open` | `w5set_close` |
| a `W5Val` that was filled | `w5v_free` |
| `W5Scan *` | `w5scan_close`, before the table is closed |
| `W5StreamWriter *` | `w5sw_finish` or `w5sw_abort` |
| `Vdb *` | `vdb_close` |
| `VdbResult *` | `vdb_result_free` |
| an array through `uint64_t **` | `free` |

Structures are filled with zeros before they are used. What you hand in stays yours and is only read during the call; what the options of a stream writer point to must live until the writer has ended.

The second argument of `w5set_open` is the reader profile; 2 is the usual one.

## Errors

A function that can fail takes `char *err, size_t errlen`, and writes a message for people there. What it returns:

- a pointer: `NULL` is an error;
- an `int`: 0 is good, unless the header says something else. Many functions give one of the `VU_E_` codes, all below 0, from `utils/utils.h`; the [list of errors](../reference/errors.md) explains them.

## Threads

A handle belongs to one thread at a time. Threads that read at the same time open the file once each. Different files, and different handles of one file, need no lock of yours. The library starts threads of its own where that makes a call faster; most calls have an argument `threads`, where 0 means "as many as useful".

## Streams

For tables larger than the memory. Reading in batches, then writing what was read into another file:

```c
#include <stdio.h>
#include <string.h>
#include <vcol.h>

int main(void) {
    char err[256] = "";
    W5Many *t = w5set_open("sales.vcol", 2, err, sizeof err);
    if (!t) { fprintf(stderr, "%s\n", err); return 1; }

    W5ScanOpt o;
    memset(&o, 0, sizeof o);                        /* all columns, all rows */
    o.batch_rows = 2;
    uint32_t cols[] = {0};
    o.cols = cols; o.nc = 1;
    W5Scan *s = w5scan_open_opt(t, &o, err, sizeof err);
    W5Val v;
    uint64_t got = 0;
    int rc = -1;
    memset(&v, 0, sizeof v);
    while (s && (rc = w5scan_next(s, &v, &got, err, sizeof err)) == 1) {
        printf("a batch of %llu rows\n", (unsigned long long)got);
        w5v_free(&v);
    }
    w5scan_close(s);

    W5Write w;
    w5_write_defaults(&w);
    memset(&o, 0, sizeof o);
    s = rc ? NULL : w5scan_open_opt(t, &o, err, sizeof err);
    W5StreamWriter *out = s ? w5sw_open("copy.vcol", &w, err, sizeof err) : NULL;
    uint64_t total = 0;
    if (out && w5sw_push_scan(out, s, err, sizeof err)) { w5sw_abort(out); out = NULL; }
    if (!out || w5sw_finish(out, &total, err, sizeof err)) rc = -1;
    else printf("%llu rows copied\n", (unsigned long long)total);
    if (s) w5scan_close(s);
    w5set_close(t);
    if (rc) { fprintf(stderr, "%s\n", err); return 1; }
    return 0;
}
```

A new table appears under its name when `w5sw_finish` returns, all at once. One long value is read in pieces with `w5blob_open`.

## Databases

```c
#include <stdio.h>
#include <string.h>
#include <vcol.h>
#include <db/db.h>

static int run(Vdb *d, const char *sql, const VdbCell *params, uint32_t n) {
    char err[256] = "";
    VdbResult *r = NULL;
    int rc = vdb_exec(d, sql, params, n, NULL, &r, err, sizeof err);
    if (rc) { fprintf(stderr, "%d: %s\n", rc, err); return rc; }
    for (uint64_t k = 0; k < vdb_result_rows(r); k++) {
        for (uint32_t c = 0; c < vdb_result_cols(r); c++) {
            const VdbCell *x = vdb_result_cell(r, k, c);
            printf("%.*s\t", (int)x->n, x->n ? x->p : "");
        }
        printf("\n");
    }
    vdb_result_free(r);
    return 0;
}

int main(void) {
    char err[256] = "";
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.create = 1;
    Vdb *d = NULL;
    if (vdb_open("shop.vcol", &o, &d, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }

    VdbCell name;
    memset(&name, 0, sizeof name);
    name.type = VDB_T_TEXT; name.p = "tea"; name.n = 3;
    int rc = run(d, "CREATE TABLE products (id serial PRIMARY KEY, name text, price numeric(10,2))", NULL, 0);
    if (!rc) rc = run(d, "INSERT INTO products (name, price) VALUES (?, 3.50)", &name, 1);
    if (!rc) rc = run(d, "SELECT id, name, price FROM products WHERE name = ?", &name, 1);

    if (vdb_close(d, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
    return rc ? 1 : 0;
}
```

Every value from outside belongs into `params`, never into the text of the command. `vdb_begin`, `vdb_commit` and `vdb_rollback` put several commands into one transaction; when `vdb_commit` gives `VU_E_CONFLICT`, another writer changed the same rows, nothing was done, and you begin again.

A file from somebody else is opened with `w5set_open_safe`; see [safe files](../getting-started/concepts.md#safe-files).

## Versions compiled against

`VCOL_RELEASE` in `vcol.h` is the version of the header, `w5_version()` that of the library that runs. Before 1.0 structures can change between versions, so compile again after an update, and refuse to run when the two differ:

```c
#include <stdio.h>
#include <string.h>
#include <vcol.h>

int main(void) {
    printf("header %s, library %s\n", VCOL_RELEASE, w5_version());
    return strcmp(VCOL_RELEASE, w5_version()) != 0;
}
```

---

[Back to the overview](README.md)
