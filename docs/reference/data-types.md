# Data types

Every column type.

> **Status:** draft for version 0.0.0. The names for SQL were tried one by one with the program of this version; how the types are stored is described under [types](../formats/layouts/types.md).

A type has a name in SQL and a short one for `--types`, Python and the other packages.

## Numbers

| In SQL | Short | Values |
|---|---|---|
| `boolean` | `b1` | true, false |
| `smallint`, `tinyint` | `i2` | 16 bits; `tinyint` is kept as `smallint` in databases |
| `integer`, `int` | `i4` | 32 bits |
| `bigint` | `i8` | 64 bits |
| | `i1`, `u1`, `u2`, `u4`, `u8` | 8 bits, and without sign, in plain files |
| `real` | `f4` | about 7 digits |
| `double precision`, `float` | `f8` | about 15 digits |
| | `f2` | about 3 digits, in plain files |
| `numeric(p, s)`, `decimal` | `decimal:s` | exact. In databases `numeric(10,2)` takes up to 18 digits, not only 10, and rounds to 2 places; `decimal(30,2)` holds longer ones |
| `money` | | exact |
| `serial`, `bigserial` | | whole numbers that count up by themselves, never null |

## Text and bytes

| In SQL | Short | Values |
|---|---|---|
| `text`, `varchar(n)`, `char(n)` | `text` | UTF-8. A longer text than `n` is refused; a shorter `char(n)` is not filled up |
| `enum('a', 'b')` | `enum:a\|b` | one of these words |
| `uuid` | | text of this kind; its form is not tested |
| `bytea`, `blob` | `bytes` | any bytes |
| `bytes(n)` | | exactly `n` bytes |
| `json`, `jsonb` | `json` | any JSON |
| `yaml` | | YAML, with its comments and its form |
| `xml`, `inet` | | text of this kind; its form is not tested |

## Dates and times

| In SQL | Short | Values |
|---|---|---|
| `date` | `date` | days |
| `timestamp`, `datetime`, `timestamp with time zone` | `datetime(us)` and other units | moments, without a time zone |
| `time`, `interval` | | kept as text; the form is not tested |

In plain files the unit can go from years to attoseconds. The smaller the unit, the shorter the time that can be said.

## Structures

| In SQL | Values |
|---|---|
| `int[]`, and `[]` behind other types | lists of any length |
| `struct(a int, b text)` | the same fields in every row |
| `vector(n)`, `halfvec(n)` | `n` numbers of 32 or 16 bits |
| `matrix(r, c)`, `tensor(a, b, c)` | numbers in up to 8 dimensions |

## Special types

| In SQL | Short | Values |
|---|---|---|
| `graph` | `graph` | nodes and edges, with attributes |
| `tree` | `tree` | nodes with one parent |
| `machine` | `machine` | states and transitions; nothing of it is run |
| `complex` | `complex:4`, `complex:8` | complex numbers |
| `fraction` | `fraction` | numerator and denominator, exact |
| `image`, `audio`, `video` | | files, kept byte for byte |
| `vcol` | | whole files of Vcol |
| | `code` | methods as words that nothing runs, only in plain files |

See [Trees and graphs](../guides/trees-and-graphs.md) and [Nested files](../guides/nested-files.md).

## Conversions

- `value::type` and `CAST(value AS type)` convert. Text that is no number or date is an error and never becomes null.
- **Numbers are rounded** where the target has fewer places: `3.7::int` is `4`.
- A value that is too large for a column is refused when it is stored: 70000 in a `smallint`. Within a calculation whole numbers have 64 bits; beyond that it is an error.
- Whole numbers become decimals and floating point by themselves. A text that holds a number is taken as one: `1 + '2'` is `3`, `1 + 'abc'` an error.
- `0.1 + 0.2` is exactly `0.3`, because such numbers are decimals; `0.1::float + 0.2::float` is not.
- A time with a zone (`'08:30:00+02'`) is refused: convert it to UTC first.
- `to_char`, `to_date` and `to_timestamp` use patterns such as `'YYYY-MM-DD'`.
- `try(expression)` gives null in place of an error.

| From another format | Becomes |
|---|---|
| CSV | the narrowest type that fits all values, or what `--types` says |
| Excel | numbers, texts, dates, truth |
| pandas, Arrow | the same type where there is one, else JSON |

## Missing values

Null is a value of its own in every type. It is not 0, not an empty text and not NaN.

| | With null |
|---|---|
| `x = NULL` | null, never true. Write `x IS NULL` |
| `sum`, `avg`, `min`, `max`, `count(x)` | pass over nulls; `count(*)` counts the rows |
| `ORDER BY x` | last when ascending |
| `UNIQUE` | several nulls are allowed |
| `NOT NULL` | refuses it |
| `coalesce(x, 0)` | the first value that is not null |

---

[Back to the overview](README.md)
