# Testing

[![Tests](https://github.com/NikhilBisht2/Hy-shell/actions/workflows/test.yml/badge.svg)](https://github.com/NikhilBisht2/Hy-shell/actions/workflows/test.yml)

Hy-shell is tested as a black box: the test script runs the real binary and checks what it prints and what exit status it returns. There are no mocks, so every test exercises the same `fork`, `pipe` and `execvp` code paths a user would hit.

The shell has a non-interactive mode (`./shell -c "command"`) that makes this easy, plus two tests that feed commands through stdin to cover the interactive loop.

## Running the tests

Needs `gcc`, `make` and `libreadline-dev` (on Windows, use WSL).

```bash
make test        # build, then run all 59 tests
make asan        # same tests under AddressSanitizer + UndefinedBehaviorSanitizer
make coverage    # same tests with gcov line and branch coverage
```

Run the script directly against any build:

```bash
bash tests/run_tests.sh ./shell
```

Each test prints `ok` or `FAIL` with the command, the expected output and the actual output. The script exits non-zero if any test fails.

## Latest results

Ubuntu 24.04, GCC 13.3:

| Metric | Result |
| ------ | ------ |
| Tests | **59 passed, 0 failed** |
| AddressSanitizer + UBSan (`make asan`) | **0 errors, 0 leaks** |
| Line coverage of `shell.c` | **79.0%** (of 267 lines) |
| Branches executed | **92.6%** (of 188) |
| Compiler warnings (`-Wall -Wextra -Wpedantic -Werror`) | **0** |

Coverage is a slight underestimate: code that runs only inside forked children (such as a builtin inside a pipeline) exits with `_exit`, so gcov never writes its counters.

CI runs all of this on every push: [Actions tab](https://github.com/NikhilBisht2/Hy-shell/actions).

## Test inventory

| Section | Tests | What it checks |
| ------- | ----- | -------------- |
| **Basic commands and builtins** | 12 | `echo` (arguments, extra spaces, none), external commands, `true` / `false`, `exit n`, non-numeric `exit`, command not found returns 127, child exit status propagates, empty line, `help` |
| **cd** | 4 | Changes directory, persists across `&&` and `;`, missing directory fails, no argument fails |
| **Chaining with `;`** | 6 | Two and three commands, runs the next command after a failure, final status is the last command's, unknown command does not stop the chain |
| **`&&` and `\|\|`** | 12 | Run and skip rules for both, mixed `&&` / `\|\|` left-to-right evaluation, long chains, chain stops at first failure, mixing with `;`, unknown command counts as failure, `exit` inside a chain |
| **Pipelines** | 13 | Builtin into a program, `tr`, `sort`, three stages, status of the last stage (both ways), `grep` match and no-match, pipelines inside `&&` and after `\|\|`, missing left or right side, empty stage |
| **Chain syntax errors** | 4 | Leading, trailing and doubled operators return status 2 and run nothing |
| **`hystat` validation** | 5 | Missing argument, `$(...)` and backticks rejected (no command injection), unknown program, real program shows the `ps` header |
| **Command line** | 1 | Unexpected arguments print usage and exit 2 |
| **Interactive loop** | 2 | Commands read from stdin, `exit n` honoured, chains work interactively, EOF exits cleanly |

## What the tests caught

Writing the suite found real bugs in the first version of the shell, all fixed:

| Bug | Symptom |
| --- | ------- |
| Exit status was never recorded | `true && echo yes` printed nothing; `&&` could never succeed |
| `\|\|` was treated as a pipe | `false \|\| echo yes` printed nothing |
| Shared `strtok` state | `echo a ; echo b` printed only `a` |
| `hystat` passed its argument to `system()` unchecked | Backticks in the argument could run arbitrary commands |
| Dangling pipes (`ls \|`) were not validated | Undefined behaviour when tokenizing a missing stage |

## Adding a test

Add one line to `tests/run_tests.sh` in the matching section:

```bash
check "name"   'command to run'   'expected stdout'   expected_status
```

Use `$'a\nb'` for multi-line expected output. Run `make test` and `make asan` before pushing.
