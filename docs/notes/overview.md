# About the project

What Vcol is, for whom, and what it is not.

> **Status:** draft for version 0.0.0.

## Purpose

Vcol keeps tables and what belongs to them in files that are small, quick to read in parts, and able to notice their own damage. One library in C does the work; every language calls the same one.

A `.vcol` file can hold a table, several tables, a database with SQL and transactions, a packed folder, or a file system. There is no server to run.

## Who it is for

- People who keep large tables as files and read parts of them.
- Programs that need a database in a file, from several languages.
- Whoever has to pass on data and wants the receiver to know that it is whole, and from whom it is.

## What it is not

- Not a database server for many computers. There is one writer at a time for each file.
- Not compatible with Parquet, SQLite or any other format or driver. Data is exchanged through import and export.
- Not a finished product: see below.

## Status

Version 0.0.0 is in development. **There has been no release,** formats can still change, and nobody outside the project has examined the security. Do not keep the only copy of important data in it. Details: [Status](status.md).

---

[Back to the overview](README.md)
