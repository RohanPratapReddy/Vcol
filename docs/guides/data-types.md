# Choosing data types

Which type to use for which data.

> **Status:** draft for version 0.0.0.

This guide helps you to choose. The full list is in the [reference](../reference/data-types.md).

## Numbers

- Whole numbers: the smallest type that surely fits. The file is compressed by what the values need, so a type that is too large costs little on the disk but more in memory.
- Money and other decimals: `numeric(10,2)` or `decimal`, never floating point, where 0.1 and 0.2 do not add up to exactly 0.3.
- Measurements: `double precision`, or `real` when seven digits are enough.
- Fractions and complex numbers have [types of their own](../reference/data-types.md#special-types).

## Text and bytes

Text is UTF-8. Bytes are kept as they are. Text of which many values are equal, such as countries, is stored once for each different value by itself; you do not have to do anything. Addresses of web pages, e-mail addresses and telephone numbers are recognised and stored in their parts.

## Dates and times

- `date` for days, `timestamp` for moments.
- **There are no time zones.** Store moments in UTC and convert them when they are shown.
- Only the parts that occur take space: a column of full hours costs less than one of seconds.

## Lists, structs and enums

| Data | Type |
|---|---|
| One of a few words | `enum('open', 'paid')`: anything else is refused |
| The same few fields in every row | `struct(street text, city text)` |
| Several values of one type | `int[]` |
| Something that differs from row to row | `json` or `yaml` |
| Fixed-size lists of numbers, such as embeddings | `vector(384)` |

Documents are stored by path inside: a path that occurs in many rows is stored and searched like a column.

## Files as values

A column can hold pictures, sound, films, any bytes, and whole `.vcol` files: `image`, `audio`, `video`, `bytea`, `vcol`. `vcol get` writes one value into a file. Many files with their folders belong rather into an [archive](archives.md) or a [file system](file-systems.md).

## Missing values

A missing value is null, in every type. It is not 0, not an empty text and not NaN. Sums and averages pass over nulls; comparing anything with null gives null. Write `IS NULL`, not `= NULL`. `NOT NULL` in a database refuses them.

---

[Back to the overview](README.md)
