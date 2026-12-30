# Design decisions

What was decided, and why.

> **Status:** draft for version 0.0.0.

## Own formats

An own format could be designed as a whole: compression that is chosen for each part, changes without writing the file again, checksums everywhere, and safe files that can be checked before use. The price is that other tools cannot read it. Therefore the [layout is published](../formats/layouts/README.md) byte by byte, and import and export are part of the program.

## Logic in C, checks in Rust

C can be called from every language and runs everywhere. Bytes from strangers are where C is dangerous, so a part in Rust looks at them first. Everything else would have meant to write each rule twice.

## Readers and writers never wait

A reader sees the state that was finished when it opened the file, and a writer never takes that away while somebody reads. Writers wait for each other, in the order in which they came, and prepare as much as possible before that. Several writers at once in one table would have needed a server.

## Nothing in a file runs unasked

Data files travel. So whatever could do something, such as triggers and procedures, is kept in a file of its own beside the data, and runs only after a person has allowed exactly this text on this computer. Pages, formulas and saved objects of other languages are read as data.

## Other programs stay outside

Vcol starts no other program by itself and contains no decoder for formats whose use is not free. Whoever needs one [brings it](../guides/add-ons.md), and decides about its licence.

---

[Back to the overview](README.md)
