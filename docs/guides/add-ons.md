# Add-ons

Your own decoders, in any language, in a process of their own.

> **Status:** draft for version 0.0.0. Add-ons were tested by the project on Linux; nothing was run for this page. Vcol ships none.

Vcol decodes only formats that it can offer freely. For others, such as most films, you can bring a decoder of your own.

## How they work

An add-on is a program in any language. Vcol starts it in a process of its own, sends it bytes and gets pictures, samples, tags or found objects back. A part in Rust checks every answer, as if it were a file from a stranger. Data in a file never depends on an add-on: the original bytes are stored.

## Writing one

The program needs one wrapper with three commands:

| Command | Does |
|---|---|
| `describe` | says what it can do |
| `serve` | reads requests from standard input and writes answers to standard output |
| `check` | tests itself, and ends with 0 or 1 |

The messages and helpers are described under [Add-ons in the C API](../reference/c-api/add-ons.md).

## Linking it

```bash
vcol addon add ./my-decoder --set 'use=video most-pixels=3840x2160'
vcol addon add ./finder --with /usr/bin/python3
vcol addon list
vcol addon test my-decoder
vcol addon off my-decoder
```

Only the owner of the account can do this. No file, query or variable can switch one on.

## Rights and safety

- It has no network, no access to your files, and little memory. On Linux the system enforces it; on other systems less can be locked, and `vcol addon list` says what is missing.
- Conditions limit when, where and for what it is used, how long and how often.
- `devices=gpu` lets it use the graphics card, and thereby its driver.
- **Whether you may use a decoder is between you and those who made it or have patents on it.** See [External programs](../legal/external-programs.md).

---

[Back to the overview](README.md)
