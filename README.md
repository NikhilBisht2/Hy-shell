# Hy-shell

[![Tests](https://github.com/NikhilBisht2/Hy-shell/actions/workflows/test.yml/badge.svg)](https://github.com/NikhilBisht2/Hy-shell/actions/workflows/test.yml)

A small Unix shell written in C. It parses a command line, forks, wires up pipes, and runs programs with `execvp`, with the exit-status rules for `&&` / `||` handled the way a real shell does.

Built as a learning project to understand what happens between typing a command and the program running.

## Features

| Area | What's implemented |
| ---- | ------------------ |
| **Command execution** | `fork` + `execvp` + `waitpid`; the child's exit status is tracked (`127` for command not found, `128+N` when killed by signal `N`) |
| **Pipelines** | `a \| b \| c` with any number of stages; status is that of the last stage; builtins work inside pipelines (`help \| grep exit`) |
| **Chaining** | `;`, `&&` and `\|\|`, evaluated left to right with correct short-circuiting; pipelines can appear inside chains (`make && ls \| wc -l`) |
| **Syntax errors** | Dangling or doubled operators (`echo x &&`, `\| cat`, `a \| \| b`) are rejected with status 2 and nothing runs |
| **Builtins** | `cd`, `echo`, `help`, `exit [n]`, `hystat <program>` |
| **Interactive use** | GNU readline line editing and history, coloured prompt, startup banner |
| **Scripting** | Non-interactive mode: `./shell -c "echo hi && echo there"`, exits with the last command's status |
| **Testing** | 59 black-box tests, run in CI with sanitizers, 79% line coverage ([details](TESTING.md)) |

## Build and run

Needs a C compiler, `make` and the readline development headers. Linux only (on Windows, use WSL).

```bash
sudo apt-get install build-essential libreadline-dev    # Debian / Ubuntu
make
./shell
```

The original one-liner still works too: `gcc shell.c -o shell -lreadline`.

```text
Hy-shell:~/home/you$ echo hello | tr a-z A-Z
HELLO
Hy-shell:~/home/you$ false || echo recovered
recovered
Hy-shell:~/home/you$ ls | wc -l && echo done
12
done
```

Non-interactive:

```bash
./shell -c "true && echo yes"          # prints: yes
./shell -c "exit 3"; echo $?           # prints: 3
```

### Builtins

| Command | Description |
| ------- | ----------- |
| `cd <dir>` | Change directory |
| `echo <text>` | Print text |
| `help` | List the builtins |
| `exit [n]` | Leave the shell with status `n` (default 0) |
| `hystat <program>` | Show PID, CPU, memory, elapsed time and thread count of running processes with that name (wraps `ps`) |

Everything else is looked up in `PATH` and run as an external program.

## How it works

```text
input line
    │
    ├─ contains ; && ||  ──▶ chainIt: split on ';'
    │                          └─ process_logical_chain: split on && / ||,
    │                             run each command only if the previous status allows it
    │
    └─ each command ──▶ run_simple
                          ├─ contains '|'  ──▶ pipeIt: one fork per stage, linked by pipe(2)
                          └─ otherwise     ──▶ tokenize ──▶ execute (builtin or fork+execvp)
```

Design notes:

- **One global `last_status`** (like `$?`). Every builtin, external command and pipeline sets it, and `&&` / `||` read it.
- **`||` is not a pipe.** Dispatch distinguishes a single `|` from `||` before choosing between a pipeline and a chain.
- **Pipelines create all pipes first**, fork one child per stage, and close every pipe end in every process so readers see EOF.
- **Children leave with `_exit`**, never `exit`, so they can't flush a duplicated copy of the parent's buffered output. The parent flushes `stdout` before every `fork`.
- **`strtok_r`, not `strtok`.** Splitting on `;` while tokenizing each segment would corrupt a shared `strtok` state.
- **`hystat` validates its argument** (letters, digits and `._+-` only) before passing it to `system()`, so it can't be used to inject shell commands.

## Tests

```bash
make test        # 59 black-box tests against the real binary
make asan        # same tests under AddressSanitizer + UndefinedBehaviorSanitizer
make coverage    # same tests with gcov line coverage
```

See [TESTING.md](TESTING.md) for results and the full test list.

## Known limitations

Deliberate scope cuts:

- No quoting or escaping: arguments are split on whitespace, so `echo "a b"` passes the quote characters through.
- No redirection (`>`, `<`, `>>`), background jobs (`&`), variables (`$HOME`), globbing (`*.c`) or `~` expansion.
- No job control or signal handling.
- `cd` requires an argument (it does not default to `$HOME`).
- `echo` is a builtin without options such as `-n`.
- `cd` and `exit` inside a pipeline run in a child process and have no effect on the shell, as in other shells.
