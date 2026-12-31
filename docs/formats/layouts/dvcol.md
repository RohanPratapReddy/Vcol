# `.dvcol`

Bytes of a file with links, summaries and pages, and what its objects say.

> **Status:** draft, in development. This format is in no release yet. The rules are those of its specification.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

What the file is for: [`.dvcol`: datasets and pages](../dvcol.md). "Reported" means that the file is used, and the part that has the problem says so.

## Diagram

```text
| header 512 | list, 64 bytes an object | contents: name, text (JSON) | repair bytes |
```

## Bytes

Little-endian. Four parts that touch: header, list, contents, repair bytes.

### Header, 512 bytes

| at | bytes | content | otherwise |
|---|---|---|---|
| 0 | 34 | `volumetric columnar storage format` | refused |
| 34 | 16 | version text, [Header](header.md#header) | refused |
| 50 | 1 | 0 | refused |
| 51 | 1 | 33; 1 in the older form | refused |
| 52 | 1 | 0xFF | refused |
| 53 | 1 | **3** | another kind of file |
| 54 | 2 | 0 | refused |
| 56 | 32 | bit `k` (byte `56 + k / 8`, bit `k mod 8`) is set exactly when an object of kind `k` is there | refused |
| 88 | 8 | size of the file with its repair bytes | refused |
| 96 | 8 | number of objects `n`, 0 .. 10,000 | refused |
| 104 | 8 | next free number: larger than every number in the list, at least 1 | refused |
| 112 | 32 | digest of the header, [Digest of the header](#digest-of-the-header) | refused |
| 144 | 32 | SHA-256 of the list | refused |
| 176 | 32 | SHA-256 of `02`, digest of object 0, digest of object 1, .. | refused |
| 208 | 3 x (8+8) | start and size of the repair bytes of header, list and contents ([Header](header.md#header)). Without repair bytes: `0, 0, 0, 0, size, 0` | refused |
| 256 | 64 | own uid, not zero. It stays the same with every change | refused |
| 320 | 64 | 0 | refused |
| 384 | 64 | uid of the data file, not zero | [Which file it belongs to](#which-file-it-belongs-to) |
| 448 | 8 | revision, from 1, one more with every change | 0 is refused |
| 456 | 8 | time of the change, ms since 1970 | |
| 464 | 8+8 | start of the list: 512; its size: `64 n` | refused |
| 480 | 8+8 | start of the contents: `512 + 64 n`; their size | refused |
| 496 | 16 | 0 | refused |

**The older form**, for data without a uid: 1 at 51, and behind byte 256: id of the database or zeros (16), revision, time (8+8), start (320) and size of the list, start (`320 + 64 n`) and size of the contents (4 x 8). The list begins at 320. It is still read.

Values 0, 1 and 2 at 53 are data, `.qvcol` and history. Programs that do not know this file refuse it as data.

### The list, 64 bytes for each object

| at | bytes | content |
|---|---|---|
| 0 | 1 | kind, from 1 |
| 1 | 1 | form of the text, from 1; this version knows 1 |
| 2 | 2 | 0 |
| 4 | 4 | number of the object, 1 .. 2^32 - 2. Rises through the list |
| 8 | 4 | number of its table in the data file; 0xFFFFFFFF: none or not known |
| 12 | 4 | bytes of the name, 1 .. 1000 |
| 16 | 4 | bytes of the text, 2 .. 1,048,576 |
| 20 | 4 | 0 |
| 24 | 8 | place of its contents in the file |
| 32 | 32 | SHA-256 of `00`, name, text |

A number is given once. When an object is gone, its number is never given again: that is what the next free number in the header is for.

### Contents

In the order of the list, each: name, text, zeros up to a multiple of 8. The first begins where the contents begin, each other one where the one before it ends. Name and text are UTF-8 without a zero byte.

### Digest of the header

SHA-256 of bytes 0 .. 511 (0 .. 319 in the older form), with 88 .. 95, 112 .. 143 and 208 .. 255 as zero. It covers the digests of list and contents, so **it stands for the whole state**. Size and places are left out because repair bytes change them; they are compared with the real file instead.

### Repair bytes

`FEC5` ([Repair bytes](partitions.md#repair-bytes)), 20 percent, over all bytes before them. A writer MUST add them, a reader MUST read a file without them. Damage is undone on a copy, which counts only when every check passes. The damaged file is then replaced, unless it may only be read or somebody is writing it.

## Text of the objects

One JSON object (RFC 8259), with these limits: no member twice in one object, at most 32 deep, no `NaN` or infinity. Otherwise refused.

**Members that are not known here:**
- in the objects of [Kinds](#kinds) and 5: ignored when used, and **kept** when the object is written again. The app says "has parts that this version does not know".
- in `steps`, `chart`, `formats`, which belong to the engine: **reported** by whoever writes them. The engine itself ignores such members without a word, so a mistyped optional member would give another result than meant. The names that it knows are in `{"do": "catalog"}`.

**Types** in this document: *text*, *number*, *yes/no*, *ref* (number of an object in this file), *column* (name of a column, as text), *far column* (`["table", "column"]`), *look* ([Look](#look)), *formula* (a text; `=` in front is allowed and means nothing).

**Names for formulas** (summaries, inputs, lines of a calculation): a letter or `_`, then letters, digits, `_`, `.`; signs outside of ASCII count as letters; at most 100 bytes; not `true` or `false`. This is what the engine takes as a parameter. What people read is `title`, a free text.

## Kinds

In all of them `title` and `about` are texts and MAY be left out. **Needed** members are bold; without one, the object is reported.

### `dataset` (1)

At most one, named `dataset`.

| member | type | |
|---|---|---|
| `title` | text | shown in place of the name of the file |
| `database` | text | which database of the file; left out: `main` |
| `first` | ref to a page | opens first |
| `pages` | list of ref | their order; pages that are not named come behind them, by number |
| `colours` | object | `"table.column"` -> object of value -> place in the palette, from 1. Never a colour |
| `sets` | list | `{"name", "values": {name of an input: value}}` |

### `table` (2)

The name is the name of the table, byte for byte.

| member | type | |
|---|---|---|
| **`columns`** | list of `[name, type]` | as `{"do": "columns"}` gave them when this was written |
| `key` | list of columns | what makes a row unique |
| `label` | formula | the short text of a row |
| `look` | object of column -> look | |

### `link` (3)

**`from`**, **`to`**: far columns. Each row of the first has at most one row in the second. Not enforced. Whether it holds is asked of the data (`count_unique` of the second column equals its rows without blanks) and reported if not. Foreign keys of a database are links without being written here; if both exist, the foreign key counts.

### `summary` (4)

| member | type | |
|---|---|---|
| **`table`** | text | the table whose rows it is worked out from |
| **`formula`** | formula | gives one value for many rows; kept letter by letter |
| `look` | look | |

It MAY name inputs and other summaries **of the same table**, at most 8 deep, not in a circle. Another table in it is reported in version 1: the choices of a page would not reach that table, and the quotient would be wrong without a sign.

### `input` (5)

**`value`**: number, text or yes/no. `min`, `max`, `step`: numbers. `values`: a list to choose from, instead of these. `look`.

Summaries and inputs share one set of names, compared without regard to capitals of ASCII.

### `sheet` (6)

**`table`**: text. `steps`, `formats`: as the engine takes them, with [Summaries](#summaries). `look`: object of column -> look. `chart`: a chart that is shown with it.

### `page` (7)

| member | type | |
|---|---|---|
| **`rows`** | list of lists of blocks | blocks beside each other; the sum of their `width` is at most 12 |
| `choices` | list of choices | in this order |
| `inputs` | list of ref | inputs shown with the choices |

### Look

How a value is shown, never what it is. All MAY be left out: `places` 0 .. 15; `thousands` yes/no; `percent` yes/no; `unit`, `before` (texts behind and in front of the value); `date`: `day`, `month`, `quarter`, `year`, `time`; `empty`: the text for no value. Signs for decimals and thousands are those of the reader's language, not of the file.

## Blocks and choices

### Blocks

Every block: **`id`** (number from 1, once in the page, never used again there), **`width`** (3, 4, 6, 8 or 12), **`kind`**. `title`, `about`. `without`: list of `id` of choices that do not count for it. `marks`: what choosing a mark elsewhere does to it: `part` (left out: this), `filter`, `stay`.

| `kind` | members |
|---|---|
| `number` | **`summary`**: ref; `compare`: condition for the other rows, or `before` (the period before the chosen one); `line`: unit of a date for a small line, with `date`: column |
| `chart` | **`table`**, `steps`, **`chart`**: as the engine takes it, with [Summaries](#summaries) |
| `sheet` | **`sheet`**: ref; `count`: rows, 10 |
| `cross` | **`table`**, `steps`, **`down`**, **`across`**: lists of columns or `{"column", "unit"}`; **`values`**: list of `{"summary"}`; `totals`: yes/no |
| `input` | **`input`**: ref |
| `calculation` | **`lines`**: list of `{"name", "title", "look"}` with `"formula"` or `"summary"` or `"value"`. A line MAY name those above it, and inputs |
| `whatif` | **`rows`**, `columns`: `{"input": ref, "values"}` or `{"input", "from", "to", "step"}`; **`of`**: ref to a summary |
| `text` | **`text`**, [Texts](#texts) |
| `picture` | **`table`**, **`column`** (of pictures), **`row`**: object of key column -> value |
| `line` | none |

An unknown `kind` is reported in its place; the other blocks work.

### Choices

**`id`** (one set of numbers with the blocks), **`kind`**, **`column`**: far column. `title`. `start`: what is chosen when the page opens. `pages`: `one` (left out: this) or `all`: the same choice on every page.

| `kind` | value of `start` and of a request | condition |
|---|---|---|
| `list`, `buttons` | list of values; `null` is a blank | `in` |
| `period` | `{"value": "this_year"}`, `{"value": "last_days", "count": 30}` | `period` |
| | `{"from", "to"}`, both included, one may be left out | `between`, `at_least`, `at_most` |
| `range` | `{"from", "to"}` | the same |
| `search` | text | `contains` |

An empty list means **no choice**, that is all rows. (To the engine an empty list means no rows. So a reader MUST leave the condition out.)

### Texts

UTF-8. `# ` and `## ` at the beginning of a line: headings; `- `: a point of a list; an empty line: a new paragraph; `**bold**`. `{name}`: the value of a summary or input with its look; `{{`: a brace. Everything else is shown as it stands. HTML is text. Addresses beginning with `https://` MAY become links, shown written out, opened only by a click and a question.

## From a block to a request

The engine does this, not the page. The result is one request for `vcol_blocks_at` with `guard` 1 (the options may not name files). It is **put together from the members named here**; nothing else of the object is passed on.

### Order

1. The rows of `table`.
2. **Choices** that reach the table, and marks chosen elsewhere with `filter`.
3. The `steps` of the block, or of its sheet.
4. Chart, groups or rows.

So choices are always about the rows as they are in the file, before anything is summed up.

### Summaries

`{"summary": 5}` stands where the engine takes a value (in `values` of a group, `y` of a chart, `of`). It becomes `{"formula": F, "name": N}`: `N` the name of the summary, `F` its formula. Names of other summaries in `F` become their formulas in brackets, found by the reader of formulas and not by searching the text: `[revenue]` is a column, `"revenue"` a text, and names bound by `LET` and `LAMBDA` stay.

    margin = revenue / SUM([amount])      revenue = SUM([price]*[amount])
    -> (SUM([price]*[amount])) / SUM([amount])

### Inputs

All inputs go along as `parameters`: the value of the request, else `value`. A value outside of `min` and `max` is refused with `VU_E_ARG`.

### Choices over links

A choice reaches a block when its column is in the table of the block, or in a table that is reached by links, each time towards the "one" side (`from` -> `to`), at most 4 links. With two ways of the same length it is reported: "sales reaches shops in two ways", and the choice does not count until one link is gone. A choice that does not reach a block: the answer names it in `"not_reached"`, and the page MUST show that.

**What it means:** a row stays when the row it points to fulfils the condition. A row that points to nothing has blanks there: it stays only when `null` is chosen. The number of rows never grows.

**How** is free. Finding the keys of the matching rows first and choosing with `in` is the fastest way. The step `lookup` MUST NOT be used without care for names: a column whose name is taken arrives as `shops.city`. With keys first, rows that point to nothing need their own condition.

### Marks with `part`

Two requests: with and without the chosen mark. Both have the same choices, and the same values on the axis: those of the request without it.

### Cross tables (in the app: "pivot table")

The step `pivot` takes no formulas. So: `group` by `down` and `across` together, and with `totals` three more groups: by `down`, by `across`, by nothing. Totals are worked out from the rows, never added up from the cells: a price per piece cannot be added. At most 200 values across; more are reported.

### Calculations

Line by line. The value of each is a parameter for those below. A line that fails is empty with its reason, and so is every line that names it.

## Which file it belongs to

`I`: uid at 384, `D`: uid of the data file. In the older form `I` is the id at 256 and `D` the id of the database, zeros when it has none (a plain file). Of a plain file (one table, no database) it always belongs.

| | |
|---|---|
| `I` zeros, or `D` zeros, or `I = D` | belongs |
| else | reported as `"other_file"`: shown, not written, until somebody says that it belongs |

A writer puts `D` into the file.

For each object `table`, with name `N` and number `K` ([The list, 64 bytes for each object](#the-list-64-bytes-for-each-object), at 8):

| in the data file | result |
|---|---|
| a table `N` | that one. Another number there: the number is corrected with the next change |
| no `N`, but a table with number `K` | `"renamed"`, with both names. Used only after a yes |
| neither | `"missing"` |

For each column in `columns`: there with the same type; `"type"`: another type; `"missing"`. A missing column with one new column of the same type is proposed as renamed, never assumed. New columns are no problem and are taken over with the next change.

A table that an object names and that has no object `table` is looked for by name alone.

**Renaming through Vcol** (table or column): the data first, then in the `.dvcol` the object `table`, all `table`, far columns, columns in steps, charts and looks, and the names in formulas. One write, one revision. If that write fails, the data has the new name, and the table above finds it.

## Rights

- **Reading** an object needs the right to read every table that it names, also through a summary or sheet. Without it, it is left out of `list`, and `get` answers as if it were not there. A page of which some blocks may be read is given with the others replaced by `{"id", "width", "kind": "hidden"}`.
- **Data** is asked with the rights of whoever asks, for each request. Nothing in the file changes that.
- **Changing** needs the right to write the file and, in a database with rights, `grant` on the tables that the object names, before and after the change.
- **Encrypted data** (sealed, or protected by the users file): no `.dvcol` is made or read for it in version 1, `VU_E_UNSUPPORTED`. Reason: it holds names of tables and values such as those in choices, readable for everybody.
- The digest says that nothing was damaged. It does not say who wrote the file. Whoever may write it can change the formula of a summary; "Where from?" shows the formula for that reason.

## Writing

1. Lock of `Config.vcol` ([Reading and writing](config-and-packages.md#reading-and-writing)). Not the lock of the data: neither waits for the other.
2. Read and check. The revision that the change is based on is compared: another one is `VU_E_CONFLICT`, nothing is written. No file counts as revision 0.
3. Make the new state. Objects that were not changed keep number, name and text **byte for byte**.
4. The checks of [Bytes](#bytes) and 3 go over the new bytes.
5. One commit of `Config.vcol`. After a power cut there is the old or the new state.

A file with an object of an unknown kind, or with a form above 1, MUST NOT be written by this version (`VU_E_UNSUPPORTED`: "made by a newer Vcol"). It is read, and those objects are listed with number and name.

Without objects the file is right. Removing the last object does not remove the file.

A list of 100 files and a `.dvcol` of some KiB are little to write. There is no second way of writing for single objects.
**It goes along** with copying, renaming and backing up the data file, and in every package ([Packages](../pkg-vcol.md)). One that is already at the target is not replaced: `VU_E_EXISTS` before anything is copied.

## Errors

| | |
|---|---|
| `VU_E_CORRUPT` | refused after [Bytes](#bytes) or 3, and not to be repaired |
| `VU_E_UNSUPPORTED` | written by a newer Vcol, or data that is encrypted |
| `VU_E_CONFLICT` | somebody else changed it since |
| `VU_E_NOTFOUND` | no such object, or no right to see it |
| `VU_E_EXISTS` | the name is taken |
| `VU_E_ARG` | the question is wrong, or an object that is to be saved lacks a needed member |
| `VU_E_PERM` | no right to change |
| `VU_E_LIMIT` | [Limits](#limits) |

**When saving**, a needed member that is missing, a mistake in a formula, a ref to nothing are refused with the object and the member. **When reading**, the same is only reported: the data may have changed since.

## Limits

| | |
|---|---|
| file without repair bytes | 16 MiB |
| objects | 10,000 |
| text of one object | 1 MiB |
| name | 1000 bytes; for formulas 100 |
| depth of JSON | 32 |
| blocks of a page; choices | 200; 50 |
| summaries within each other | 8 |
| links in a row | 4 |
| memory of a request | 256 MiB |
| time of a request | none; "Stop" works |

---

[Back to the overview](README.md)
