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

## Functions in formulas and SQL

An add-on can also offer functions. They are called by the name of the add-on and the function: `=SHOP.PRICE([net], 0.2)` in a formula, `SELECT shop.price(net) FROM t` in SQL. `vcol addon functions` lists them; `vcol addon try SHOP.PRICE 100` calls one by hand. SQL sends rows in blocks (256 at first, up to 8,192, and about 4 MiB at most), so one process does the work of many rows.

- A blank input is passed over unless the function says it takes blanks; a missing optional input gets its default.
- An error in one row is `#VALUE!` in a formula; in SQL the command ends with the text of the add-on.
- A row whose value is never used (`CASE WHEN .. END`) is no error, even when its inputs cannot be worked out.
- Views, pages and sheets that are stored in a file may call an add-on only after you said yes for that file: `vcol addon allow shop.vcol shop`. What you type yourself needs no yes.
- An add-on that is missing or switched off stops the whole formula: Vcol never puts in a value of its own.
- No function takes program code, and add-ons whose names begin like PY, PYTHON, EXEC, EVAL, CODE or SCRIPT cannot have functions.

For Python there is a small helper, `sdks/python/vcol_addon.py`: mark functions with `@function` and end the file with `main("shop", "1.0")`. The types come from the annotations.

## Libraries in other languages

`vcol addon attach shop python ./pricing` makes a library into the add-on `shop-python`. Its functions are then `SHOP.NET(..)` and so on. Vcol lays out a small host for the language with a copy of the library, and adds it like any other add-on, with the same questions and locks. `vcol addon look shop-python` says, for every function found, whether it is ready, needs a word from you (a type that the library does not say), or is not possible, and why.

| Language | Functions found from | Words needed |
|---|---|---|
| Python | annotations | where an input or the result has none |
| JavaScript, TypeScript | a `.d.ts` beside the module, or the `.ts` file itself (simple lines; Node 24 or later) | for everything else, such as lists |
| Java, Kotlin | public static methods of the jar | for a name with several meanings |
| Ruby | names only; `tax_rates.rb` needs `module TaxRates` | always |
| C, C++, Rust | nothing: built from your words with your compiler (`vcol dev on g++`, `on rust`) | always |

The words are a JSON file (`--words`), with a list `func`: `{"name": "NET", "call": "pricing::net", "in": [{"name": "gross", "type": "number"}], "out": "number"}`; for C and C++ also `"header"` and `"link": ["-lpricing"]`. A result has to fit its type exactly: 2.7 for a whole number, a text for a number or a value that is too large is an error of its row, never rounded or cut. An input with `"default": "null"` that is left out is not passed at all, so the default of the library itself counts. What the library prints does no harm; it goes to the log.

JavaScript has only numbers of 53 bits, and dates in milliseconds: a value that does not fit is an error of its row. When `ruby` or `python3` on PATH is only a stand-in of mise, asdf, rbenv or pyenv, `attach` says so: put the folder of the real program first. Vcol installs nothing: run pip, npm, gem or cargo yourself, before. Not yet: objects, libraries that call each other, Windows.

## LibreOffice and ffmpeg in formulas

When you have linked LibreOffice or ffmpeg (`vcol external link libreoffice`) and also want them in formulas, add `"functions"` to their `"for"` in `addon.json` and run `vcol addon sync`. Then `=OFFICE.SQRT([x])` uses a function of your LibreOffice Calc, and `=FFMPEG.FILTER([picture], "scale", "w=640:h=-1")` runs one filter of your ffmpeg over a picture or a sound.

- Only filters that touch nothing but the picture or sound are offered, and Calc functions that reach outside (WEBSERVICE, INDIRECT, HYPERLINK and the like) are refused.
- The `"limits"` in `addon.json` count for formulas too. `ask`, `per-hour`, `processes` and `threads` cannot be kept there, so an entry with one of them is not used in formulas.
- Results of Calc keep their type: a text stays a text (`005`), a date a date. Numbers have the 15 digits that Calc writes.
- Both run behind the locks: their own folder, no network (LibreOffice only its pipe), and nothing else written.
- The first OFFICE call makes a profile for LibreOffice and takes about a minute; later ones about a second.

## Rights and safety

- It has no network, no access to your files, and little memory. On Linux the system enforces it; on other systems less can be locked, and `vcol addon list` says what is missing.
- Conditions limit when, where and for what it is used, how long and how often.
- An add-on starts only when `allowlist.json` has it and `denylist.json` does not: [`vcol lists`](../reference/cli/safety.md#vcol-lists).
- `devices=gpu` lets it use the graphics card, and thereby its driver.
- **Whether you may use a decoder is between you and those who made it or have patents on it.** See [External programs](../legal/external-programs.md).

---

[Back to the overview](README.md)
