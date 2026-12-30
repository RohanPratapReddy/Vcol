# The app in the browser

Look at and change files on a page that `vcol app` serves.

> **Status:** draft for version 0.0.0. Written from the program of this version; the service was tested on Linux and tried on Windows.

`vcol app` shows files in the browser of this computer.

## Starting

```bash
vcol app                      # the files of this folder
vcol app data shop.vcol       # these folders and files
```

The address that it prints works once, for 30 seconds, and only on this computer. Nobody else on the network can reach it. It ends 30 seconds after the last page was closed; `--idle` changes that. `--no-browser` only prints the address.

## Files

The page lists the folders that were named at the start, and nothing outside of them. A table is shown page by page, however long it is. Values can be changed in place; changes are saved when you say so, or by [autosave](autosave.md). When another program changes the file, the page shows the new state.

## Queries

SQL, document and key commands are run in the page, with the names of tables and functions offered while you write. Commands that change something ask first. A query that takes too long can be stopped.

## Import and export

Files are sent to the service, looked at, and imported with the types that you choose. Exports are written as CSV, JSON lines, Excel or a dump. Long work goes on when the page is closed; its result is there when you come back.

## Servers

Files of other computers that run [`vcol net serve`](network.md) can be opened in the same page. You need a key of your own and the key of the server.

## Users

Without a file of users, whoever has the address may do what your account may do. With one ([`vcol users`](security.md#users)), everybody signs in and can do only what their permissions allow. Who does nothing for 30 minutes is signed out.

---

[Back to the overview](README.md)
