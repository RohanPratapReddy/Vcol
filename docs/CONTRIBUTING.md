# Contributing

How to report a problem, propose a change and send code.

> **Status:** draft.

> Building, tests and style: [developer documentation](contributing/README.md).

## Before you start

- For small repairs send a pull request at once. For everything else open an issue first, so that no work is wasted.
- Formats, new dependencies and new public calls are always discussed first.
- The [code of conduct](CODE_OF_CONDUCT.md) is meant for everybody here.

## Reporting a problem

See [Support](SUPPORT.md#reporting-a-bug). Security problems never in public: [SECURITY.md](../SECURITY.md).

## Proposing a change

Open an [issue](https://github.com/RohanPratapReddy/Vcol/issues) and say

1. what you want to do and cannot,
2. what you propose,
3. what else you have thought of,
4. whether existing files or programs are concerned.

## Sending code

1. Fork, and make a branch.
2. One subject for each pull request.
3. Logic in C, checks of foreign bytes in Rust, thin calls in the packages: [style](contributing/coding-style.md).
4. A test, and the pages that it concerns.
5. Run [the tests](contributing/testing.md#before-a-pull-request), and say which ones you did not run.

The repository uses SHA-256 for its commits, so you need a recent Git.

## Licence of contributions

What you send comes under the [Apache License 2.0](../LICENSE), by its section 5. Send only what you wrote yourself or may pass on under it.

- Name the source of everything that you took from elsewhere, also of single tables and algorithms.
- Say so when you know of a patent that your change could need.
- If a tool wrote parts of it, say so. You answer for it as for your own code.

## Review

The maintainer reads every pull request; there is no promised time. It can be refused, with a reason, also when it is good: every feature has to be kept up. Changes to formats and to security take longest.

---

[Back to the overview](README.md)
