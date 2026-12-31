# Known limits

What does not work, or not yet.

> **Status:** draft for version 0.0.0. The list holds what is known; it is not complete.

## Files

- Formats can change before 1.0. Files from before the header of 256 bytes are refused.
- One writer at a time for each file.
- Files on network drives must not be written to by several programs.
- Repair bytes belong to one state; after a change they have to be made again.
- Older versions of a file that others still have cannot be called back.

## Databases

- No `ON DELETE CASCADE`, no defaults that are worked out, such as `now()`, and no `COPY FROM STDIN`.
- No indexes; a search in an unsorted column reads all of it.
- `time`, `interval`, `uuid`, `inet` and `xml` are kept as text, and their form is not tested.
- `numeric(10,2)` rounds to 2 places but takes more than 10 digits.
- `CREATE VERSIONS` fails with partitioned tables.
- Two branches of an archive that were both changed cannot be merged. `vcol ver` does not take file systems, which keep versions of their own.
- Nothing takes over by itself when a primary is lost.

## Platforms

- Most tests run on Linux with x86-64. Windows is tested by the automatic builds; macOS much less, and its jobs did not always start.
- Mounting on Windows and macOS was never run.
- On Windows a file with repair bytes cannot be changed while another program has it open for longer.
- Cards of AMD and Intel, and Intel QAT, are switched off until they have been tested.
- Safety locks for add-ons and archives from strangers are strongest on Linux.

## SDKs

- No package is in a registry; all are built from source.
- With `-std=c11` the header does not compile; take `-std=gnu11`.
- Python has no type hints.
- Seals are made only with the program.

## Viewers

- They are in development and not published. Tested on Linux only.
- Pictures: PNG, JPEG, GIF, BMP, TIFF, QOI, TGA, WebP without loss, and some camera files.
- Sound: WAV, FLAC, AIFF, AU, MP3, Vorbis. Film: GIF, moving WebP, and AVI with JPEG pictures.
- Tables: CSV, TSV, JSON, Excel, Parquet. A Parquet file packed with Brotli is refused.
- H.264, H.265, VP8, VP9, AV1, AAC, Opus and HEIC are not decoded without an [add-on](../guides/add-ons.md).

---

[Back to the overview](README.md)
