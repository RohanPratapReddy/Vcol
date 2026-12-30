# How Vcol is tested

What is checked, how, and what is not.

> **Status:** draft for version 0.0.0.

## Kinds of tests

| Kind | What it does |
|---|---|
| Programs in C | write, change and read; compare every value |
| Scripts for the program and the app | run commands as a person would |
| Tests of the packages | the same calls in every language |
| Ending programs in the middle | the file has to be in the old or in the new state |
| Threads and processes against each other | with ThreadSanitizer as well |
| Damaged files | single bits and cut files have to be noticed |

They also run with AddressSanitizer and UBSan.

## Independent checker

A second reader in C shares no code with the library. Both read the same files and have to agree on every value, and on what is refused. For safe files the reader in Rust is the third.

## Fuzzing

libFuzzer changes files, commands, dumps and messages at random. There is a target for tables, databases, commands, dumps, trees, lookup files, archives, safe files, and messages of the page. Automatic builds run each for 30 seconds; longer runs find more.

## Platforms

Automatic builds use Linux on x86-64 and ARM64, Windows, and macOS. See [Status](status.md#platforms).

## What is not tested

- Power cuts of real computers and broken disks; they are imitated by ending programs.
- Mounting on Windows and macOS.
- Cards by AMD and Intel, and QAT.
- Files of many terabytes.
- Attacks by experts from outside.

---

[Back to the overview](README.md)
