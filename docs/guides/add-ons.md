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

## addon.json

What is linked stands in `config/addon.json` ([`vcol setup`](../reference/cli/program.md#vcol-setup) makes it), one entry for each:

```json
{
  "version": 1,
  "addons": [
    {"name": "my-decoder", "lang": "any", "type": "wrapper", "path": "/home/me/my-decoder", "link": "links/my-decoder",
     "limits": {"use": "video", "most-pixels": "3840x2160"}},
    {"name": "ffmpeg", "lang": "any", "type": "program", "path": "/usr/bin/ffmpeg", "link": "links/ffmpeg", "for": ["viewers"]}
  ]
}
```

`vcol addon add`, `vcol external link` and the other commands write into it; you may change it by hand as well:

- delete an entry, or write `"on": false`: it stops at once;
- narrower `limits`: they count at once;
- a new entry, another `path` or wider `limits`: only after `vcol addon sync`, which tries it and asks;
- a mistake switches off only that entry; `vcol addon sync` says the line. A file that is no JSON, or that other accounts can change, starts nothing.

`link` is a link in `config/links/` to the program, so that nothing is searched. If it leads elsewhere, the add-on does not start until `vcol addon sync` makes it anew.

`hash` is written by Vcol: the SHA-256 of the file behind the link, mixed with a secret random number that only Vcol keeps, in its encrypted file `addon.dat`. If the file, the link or the hash is changed, the add-on does not start, and `vcol addon sync` asks you again. If `addon.dat` is lost, every add-on is asked again; nothing else is lost. The file can be read only by your account. Where its key is: `vcol setup --where` (the key store of Windows, the Keychain of macOS, or the Secret Service of a Linux desktop when libsecret is installed; where there is none, a key hidden in the program, which stops other accounts and copies to other computers, but not the owner of the computer).
LibreOffice, ffmpeg and git stand in it as `office`, `ffmpeg` and `git`.

## Rights and safety

- It has no network, no access to your files, and little memory. On Linux the system enforces it; on other systems less can be locked, and `vcol addon list` says what is missing.
- Conditions limit when, where and for what it is used, how long and how often.
- `devices=gpu` lets it use the graphics card, and thereby its driver.
- **Whether you may use a decoder is between you and those who made it or have patents on it.** See [External programs](../legal/external-programs.md).

---

[Back to the overview](README.md)
