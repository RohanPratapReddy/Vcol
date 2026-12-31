# Protocol of the app service

The messages between `vcol app` and its page.

> **Status:** draft for version 0.0.0. Written from `app.proto` of this version. The messages can change without notice until the first release.

## Connection

[`vcol app`](cli/databases.md#vcol-app) serves a page on this computer and talks to it over one WebSocket. Every binary message of the WebSocket is one message of [Protocol Buffers](https://protobuf.dev/): `Ask` from the page, `Say` from the service. Values of tables use the messages of `vcolnet.proto`.

1. The program opens the page with a code in its address, which works once.
2. The first message is `Hello` with that code, or with the secret that an earlier `Welcome` gave.
3. The answer is `Welcome`: a secret for the next connection, the version, the names of the folders, whether somebody has to sign in, and with whom.

A page that was not opened by the program gets no answer. The service only listens on this computer unless it was started otherwise.

## Questions

Each `Ask` has a number of its own, `id`, which is not 0. `quiet` says that the page asks by itself, so that it does not keep a user signed in.

| Group | Messages |
|---|---|
| Begin | `Hello`, `Login`, `Password`, `Logout`, `OauthStart`, `OauthWait` |
| Files | `List`, `Open`, `Close`, `Look` (say when the file changes) |
| Data | `Query`, `Page` (more rows), `Drop` (a result is not needed any more), `Cancel`, `Do` |
| Long work | `Take` and `Part` (send a file), `Work`, `Jobs`, `Follow` |
| Other computers | `Servers`, `Server`, `Node` |
| About a file | `History`, `Autosave` |
| Archives, file systems, versions, seals, sets of files and more | `Use`, with `of` for the part and JSON in `ask` |
| Users | `Users`, `UserSet`, `UserRemove` |

`Query` runs commands of SQL. With `change` it goes to the thread that changes, where `BEGIN` and `COMMIT` hold; without it only reading is possible. Values from people go into `param`, never into the text.

### Files that the page brings

`Use` with `of` = `drop` takes files from the computer of the person. They lie in the folder with the number 900, which is in no list, under a random name for each time: `ID/photos/a.png`. All messages that open files take this folder and path.

| `do` | Asks | Answer |
|---|---|---|
| `limits` | | `file`, `all`, `files`, `part`, `free` |
| `begin` | `name`, `size`, and `in` to add to what was brought before | `in`, `folder`, `path` |
| `part` | `path` of the message, `at`, and the bytes in `data`. The same part again does no harm | `got` |
| `end` | `path` of the message | `size`, `is` (`vcol`, `sqlite`, `dump`, `zip`, `tar`, `table`, `file`), `kind`, `as`, `sure`, and `from` for a dump |
| `keep` | `path`, `to_folder`, `to_path`, `replace` | `bytes`: the copy is in a folder of the service |
| `list`, `close` | `close`: `in` | what is there; `true` |

They go when the page goes. With users, only the page that brought them has rights on them, and nobody gets rights on anything else that way. `archive` and `database` have `from`: a `.zip` or `.tar` becomes an archive at `to_path`, a dump or an SQLite file a database. No statement of a dump is run.

## Answers

Each `Say` has the `id` of its question. An answer can come in several parts; the last one has `end`. Answers to different questions come in any order. With `id` 0 the service speaks by itself.

| Message | Says |
|---|---|
| `Welcome`, `SignedIn`, `SignedOut`, `Oauth` | Who is there and what they may do |
| `Entries`, `Opened` | Files, and the number of an open one |
| `Head`, `Batch`, `Tail` | The columns, the rows and the end of a result |
| `Done` | It is done, with a number and JSON if there is some |
| `Fail` | It is not done |
| `Changed` | Which tables of a file have changed |
| `Progress`, `Works` | How far long work is |
| `Farther` | The state of other computers |

## Streams

- Rows come in batches by column: a list of values and one bit for each null. Without `keep` only the first rows come; with it `Page` asks for more.
- A file for an import is sent with `Take` and then `Part` after `Part`.
- Long work goes on when the page is closed. `Jobs` lists it afterwards, and `Follow` hears its result, once.

## Errors

`Fail` has the code of the [library](errors.md) and its text. `rows` lists the rows that were refused. `cut` is there when the connection to another computer broke: 1 means that nobody knows whether the change was made, 2 that it was not. What came before a `Fail` within the same answer counts, command by command.

## Versions

Numbers of fields are never used twice, so an older side passes over what it does not know. `Welcome` names the version of the service. Page and service are delivered together and belong to the same version.

---

[Back to the overview](README.md)
