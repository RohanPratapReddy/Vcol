# Measurements

Numbers, and how to repeat them.

> **Status:** draft for version 0.0.0. Measured by the project on 2026-12-23 with an earlier state of this version. Not repeated for this page, and not by anybody else.

## Method

26 public tables from Hugging Face and OpenML, up to a million rows, were written as Vcol, as Parquet with zstd, and as Arrow IPC with zstd. Every reading opened the file anew; the best of 3 to 5 runs counts. Files were in the memory of the system, so the speed of the disk plays no part. Every result was compared with the original.

Numbers of a project about itself deserve doubt. Measure with your own data.

## Computer

6 processors, Linux.

## Results

How often Vcol was the best or as good as the best, over 26 tables:

| | |
|---|---|
| Size of the file | 26 of 26 |
| Reading one column | 22 of 26 |
| Fetching rows by a value | 64 of 77 questions |
| Reading everything | 13 of 26 |
| The same values back | 26 of 26 |

Some of them, in megabytes and milliseconds:

| Table | Rows | Vcol / Parquet / Arrow: size | read all | one column | write, seconds (Vcol / Parquet) |
|---|---|---|---|---|---|
| Higgs | 940,160 | 55.2 / 65.4 / 102.0 | 113 / 164 / 71 | 2.6 / 9.2 / 61 | 3.1 / 1.2 |
| Airlines, delays | 1,000,000 | 5.3 / 5.5 / 7.9 | 18 / 33 / 28 | 1.0 / 5.4 / 25 | 0.96 / 0.14 |
| Job offers | 785,741 | 25.0 / 40.8 / 65.0 | 1133 / 973 / 1222 | 9.2 / 85 / 176 | 14.7 / 1.4 |
| News texts | 120,000 | 9.2 / 12.1 / 11.8 | 181 / 92 / 65 | 175 / 88 / 66 | 1.3 / 0.2 |

**Weak points:** writing took 2.6 to 11 times as long as with Parquet in these four tables, and long texts are read up to three times slower.

One changed bit in a file was noticed by Vcol every time (1,560 of 1,560). With the settings used here, Parquet noticed 406 and Arrow IPC 301 of them. Parquet can write checksums too when it is told so.

## Repeating them

The scripts are not in the published repository yet. Until they are, take a table of your own:

```bash
vcol import table.csv table.vcol --metrics
ls -l table.*
vcol cat table.vcol -c one_column --metrics > /dev/null
```

---

[Back to the overview](README.md)
