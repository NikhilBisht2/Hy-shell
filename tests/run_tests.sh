#!/usr/bin/env bash
# Black-box test suite for Hy-shell.
# Runs the shell non-interactively (./shell -c "...") and checks stdout + exit status.
# Usage: tests/run_tests.sh [path-to-shell]      (default: ./shell)

BIN="${1:-./shell}"
pass=0
fail=0

# check "name" "command" "expected stdout" expected_status
check() {
    local name="$1" cmd="$2" want_out="$3" want_status="$4"
    local out status
    out=$(timeout 5 "$BIN" -c "$cmd" 2>/dev/null)
    status=$?
    if [[ "$out" == "$want_out" && "$status" == "$want_status" ]]; then
        printf 'ok   %s\n' "$name"
        pass=$((pass + 1))
    else
        printf 'FAIL %s\n     cmd:      %s\n     want:     %q (status %s)\n     got:      %q (status %s)\n' \
            "$name" "$cmd" "$want_out" "$want_status" "$out" "$status"
        fail=$((fail + 1))
    fi
}

section() { printf '\n== %s ==\n' "$1"; }

section "basic commands and builtins"
check "echo prints its arguments"        'echo hello world'      'hello world' 0
check "echo collapses extra spaces"      'echo a    b'           'a b'         0
check "echo with no arguments"           'echo'                  ''            0
check "external command runs"            'printf ok\n'           'ok'          0
check "true exits 0"                     'true'                  ''            0
check "false exits 1"                    'false'                 ''            1
check "exit with code"                   'exit 3'                ''            3
check "exit with non-numeric code"       'exit abc'              ''            2
check "unknown command gives 127"        'no_such_command_xyz'   ''            127
check "child exit status propagates"     'test -d /no/such/dir'  ''            1
check "empty line does nothing"          ''                      ''            0
check "help lists builtins"              'help | grep -c available' '1'        0

section "cd"
check "cd changes directory"             'cd / ; pwd'            '/'           0
check "cd to missing dir fails"          'cd /no/such/dir'       ''            1
check "cd without argument fails"        'cd'                    ''            1
check "cd persists across &&"            'cd / && pwd'           '/'           0

section "command chaining with ;"
check "two commands"                     'echo a ; echo b'       $'a\nb'       0
check "three commands"                   'echo a; echo b; echo c' $'a\nb\nc'   0
check "runs next even after failure"     'false ; echo after'    'after'       0
check "status is that of last command"   'false ; true'          ''            0
check "status of last command (fail)"    'true ; false'          ''            1
check "unknown command does not stop ;"  'no_such_cmd_xyz ; echo b' 'b'        0

section "&& and ||"
check "&& runs on success"               'true && echo yes'      'yes'         0
check "&& skips on failure"              'false && echo no'      ''            1
check "|| runs on failure"               'false || echo yes'     'yes'         0
check "|| skips on success"              'true || echo no'       ''            0
check "&& then ||"                       'false && echo a || echo b' 'b'       0
check "|| then &&"                       'true || echo a && echo b'  'b'       0
check "long && chain"                    'echo a && echo b && echo c' $'a\nb\nc' 0
check "long || chain"                    'false || false || echo z'   'z'      0
check "chain stops at first failure"     'echo a && false && echo c'  'a'      1
check "mix of ; and &&"                  'echo a ; false && echo b ; echo c' $'a\nc' 0
check "unknown command counts as failure" 'no_such_cmd_xyz || echo fallback' 'fallback' 0
check "exit inside a chain exits"        'echo a && exit 4 ; echo never' 'a'   4

section "pipelines"
check "builtin echo into cat"            'echo hello | cat'      'hello'       0
check "uppercase with tr"                'echo hello | tr a-z A-Z' 'HELLO'     0
check "sort two stages"                  'printf b\na\nc\n | sort' $'a\nb\nc'  0
check "three stages"                     'printf a\nb\na\n | sort | uniq | wc -l' '2' 0
check "status is last stage (fail)"      'echo x | false'        ''            1
check "status is last stage (ok)"        'false | true'          ''            0
check "grep match"                       'echo abc | grep b'     'abc'         0
check "grep no match returns 1"          'echo abc | grep zzz'   ''            1
check "pipe inside && chain"             'echo a | cat && echo b' $'a\nb'      0
check "pipe after ||"                    'false || echo a | tr a-z A-Z' 'A'    0
check "pipe missing right side"          'echo hi |'             ''            2
check "pipe missing left side"           '| cat'                 ''            2
check "empty stage between pipes"        'echo a | | cat'        ''            2

section "chain syntax errors"
check "leading &&"                       '&& echo x'             ''            2
check "trailing &&"                      'echo x &&'             ''            2
check "double operator"                  'echo a && && echo b'   ''            2
check "nothing runs on syntax error"     'echo a && || echo b'   ''            2

section "hystat input validation"
check "missing argument"                 'hystat'                ''            1
check "rejects shell metacharacters"     'hystat $(id)'          ''            1
check "rejects backticks"                'hystat a`id`'          ''            1
check "unknown program"                  'hystat no_such_prog_xyz' ''          1
if command -v ps >/dev/null 2>&1; then
    check "shows ps header for a real program" 'hystat sh | grep -c PID' '1'  0
fi

section "command line"
"$BIN" extra-arg >/dev/null 2>&1; status=$?
if [[ $status == 2 ]]; then printf 'ok   %s\n' "unexpected argument prints usage (status 2)"; pass=$((pass+1))
else printf 'FAIL %s (status %s)\n' "unexpected argument prints usage" "$status"; fail=$((fail+1)); fi

section "interactive loop (stdin, not a tty)"
out=$(printf 'echo interactive-ok\nexit 4\n' | timeout 5 "$BIN" 2>/dev/null); status=$?
if [[ "$out" == *interactive-ok* && $status == 4 ]]; then
    printf 'ok   %s\n' "reads commands from stdin and honours exit code"; pass=$((pass+1))
else
    printf 'FAIL %s (status %s)\n' "reads commands from stdin and honours exit code" "$status"; fail=$((fail+1))
fi
out=$(printf 'echo hi ; echo there\nfalse || echo recovered\n' | timeout 5 "$BIN" 2>/dev/null); status=$?
if [[ "$out" == *there* && "$out" == *recovered* && $status == 0 ]]; then
    printf 'ok   %s\n' "chains work in the interactive loop; EOF exits cleanly"; pass=$((pass+1))
else
    printf 'FAIL %s (status %s)\n' "chains work in the interactive loop; EOF exits cleanly" "$status"; fail=$((fail+1))
fi

printf '\n%d passed, %d failed\n' "$pass" "$fail"
[[ $fail -eq 0 ]]
