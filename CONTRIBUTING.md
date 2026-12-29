# Contributing

How to send a change. The rules for the code are in [docs/CONTRACT.md](docs/CONTRACT.md).

## Before you start

- For a small fix, open a pull request. For anything larger, open an issue first and say what you plan, so that nobody builds what will not be taken.
- The project is C and nothing else (C++ is tolerated). A file in another language stops the build: see the language rule in [docs/CONTRACT.md](docs/CONTRACT.md).
- Only OpenSSL is third-party. Code is never copied from other engines; it is written from the specs.
- By sending a change you agree that it comes under the [Mozilla Public License 2.0](LICENSE), like the rest.

## Build and test

    make openssl -j8      # once
    make -j8              # the browser and the tools
    make lint langcheck   # readability and language rules
    make suite            # the whole browser from outside
    make CFG=debug test-css   # the unit tests of one module, with ASan and UBSan

[docs/PLATFORMS.md](docs/PLATFORMS.md) says what is known to work on Windows, Linux and Android.

## Sending a pull request

- Keep one concern in a pull request.
- Fill in the template: what changes, what you ran, the linked issue, whether an AI tool helped (and which), and what breaks.
- A change adds a test that fails without it. Tests give web content from C strings, not from files.
- Commit messages are one short line, in the form of the history: `net: fix redirect over h2`.
- Text in documents uses no em dash.
- `make lint langcheck` and `make suite` pass on your machine.

## What the checks do

| Check | Rule |
|---|---|
| `pr / rules` | On every pull request: at most 1000 changed lines (`assets/` and generated tables do not count, a binary file counts as 100), no new `-l` flag or URL in the Makefile, no new archive, program or `third_party/` file, no em dash in documents, and every section of the template filled in. |
| `ci / linux` | `make lint langcheck`, the build, and the network tests. Runs on a release, by hand, or when a maintainer adds the label `run-ci` to a pull request. |
| `codeql / analyze` | A security scan of the C code. Runs weekly or by hand. |

Builds do not run on every pull request or push. Run `make lint langcheck` and `make suite` yourself before you send a pull request.

A maintainer can waive two rules with a label: `size-ok` for a change that has to be large, and `deps-ok` for a library that was agreed on beforehand.

## Labels

Pull requests get an `area:` or `platform:` label from the files they change. Maintainers add a priority to issues:

| Label | Means |
|---|---|
| `P0` | Security, or lost data |
| `P1` | A wrong result or a crash that many will meet |
| `P2` | An edge case |
| `P3` | Minor |
