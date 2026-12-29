# Notes for people and tools that write code here

Read [docs/CONTRACT.md](docs/CONTRACT.md) first. It has the layout and the readability rules, and `make lint` enforces them. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) is the map of the code and the mistakes to look for. [CONTRIBUTING.md](CONTRIBUTING.md) has the rules for a pull request.

## Commands

    make openssl -j8
    make -j8
    make lint langcheck
    make CFG=debug test-<module>
    make suite

Run `make lint langcheck` before you say a change is done. Do not run `make format`; format only the files you changed with `clang-format -i`.

## Rules

- C only. No scripts and no files in another language, tests and tools included.
- Look for what the project already has before you write a helper. Delete what a change makes dead.
- The only comment is a docblock on a function definition: a short summary, `@param name (Type)` for each parameter, `@return (Type)`.
- Never commit anything under `third_party/`, special-case a test, or weaken one.
- A change adds a test that fails without it.
- Commit messages are one short line, like the history: `module: what changed`.
- No em dashes in text. No new dependency.
- A pull request describes what was run and says which AI tool helped, or `None`.
