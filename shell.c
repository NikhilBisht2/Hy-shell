/*
 * Hy-shell: a small Unix shell written in C.
 *
 * Features: command execution (fork/execvp), builtins (cd, help, echo, exit,
 * hystat), pipelines (a | b | c), command chaining (;  &&  ||) with correct
 * exit-status handling, readline line editing and history, and a
 * non-interactive mode:  ./shell -c "echo hi && echo there"
 */

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <readline/readline.h>
#include <readline/history.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define TOK_DELIM   " \t\r\n"
#define PIPE_DELIM  "|"
#define MAX_CHAIN   100   /* max commands joined by && / || on one line */
#define MAX_STAGES  64    /* max commands in one pipeline */

/* Exit status of the most recently executed command (like $? in sh). */
static int last_status = 0;

char **tokenize(char *line);
int execute(char **args);
int shell_exit(char **args);
void startup_banner(void);
int pipeIt(char *line);
int chainIt(char *line);
int process_logical_chain(char *line);
int should_run(int prev_status, const char *op);
int run_simple(char *cmd);
int run_line(char *line);

/* ---------- small helpers ---------- */

/* True if s contains a single '|' (a pipe), ignoring the "||" operator. */
static int has_pipe(const char *s) {
    for (int i = 0; s[i]; i++) {
        if (s[i] == '|') {
            if (s[i + 1] == '|') { i++; continue; }
            return 1;
        }
    }
    return 0;
}

static int has_chain(const char *s) {
    return strstr(s, "&&") || strstr(s, "||") || strchr(s, ';');
}

static int is_blank(const char *s) {
    for (; *s; s++)
        if (!isspace((unsigned char)*s)) return 0;
    return 1;
}

static int is_builtin(const char *name) {
    static const char *names[] = { "exit", "cd", "help", "echo", "hystat", NULL };
    for (int i = 0; names[i]; i++)
        if (strcmp(name, names[i]) == 0) return 1;
    return 0;
}

/* Only allow names that cannot be interpreted by /bin/sh (hystat uses system()). */
static int safe_name(const char *s) {
    if (*s == '\0') return 0;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && !strchr("._+-", *s)) return 0;
    return 1;
}

static int status_from_wait(int wstatus) {
    if (WIFEXITED(wstatus)) return WEXITSTATUS(wstatus);
    if (WIFSIGNALED(wstatus)) return 128 + WTERMSIG(wstatus);
    if (WIFSTOPPED(wstatus)) return 128 + WSTOPSIG(wstatus);
    return 1;
}

/* ---------- main loop ---------- */

void loop(void) {
    char *line;
    int keep_going = 1;

    do {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "?");

        char prompt[PATH_MAX + 50];
        snprintf(prompt, sizeof(prompt),
                 "\001\033[1;36m\002Hy-shell\001\033[0m\002:\001\033[1;34m\002~%s\001\033[0m\002$ ", cwd);

        line = readline(prompt);

        if (!line) {            /* Ctrl+D / EOF */
            printf("\n");
            break;
        }

        if (*line) {
            add_history(line);
            keep_going = run_line(line);
        }

        free(line);
    } while (keep_going);
}

/* Run one full input line. Returns 0 if the shell should exit. */
int run_line(char *line) {
    if (has_chain(line)) return chainIt(line);
    return run_simple(line);
}

/* Run a single command or pipeline (no ; && ||). Returns 0 if shell should exit. */
int run_simple(char *cmd) {
    if (has_pipe(cmd)) return pipeIt(cmd);

    char **args = tokenize(cmd);
    int keep_going = execute(args);
    free(args);
    return keep_going;
}

/* ---------- chaining: ;  &&  || ---------- */

int chainIt(char *line) {
    char *save = NULL;
    /* strtok_r keeps its own state, so nested tokenizing cannot corrupt it. */
    char *segment = strtok_r(line, ";", &save);
    while (segment != NULL) {
        if (!process_logical_chain(segment)) return 0;
        segment = strtok_r(NULL, ";", &save);
    }
    return 1;
}

int process_logical_chain(char *line) {
    char *commands[MAX_CHAIN];
    char operators[MAX_CHAIN][3];
    int cmd_count = 0, op_count = 0;
    int ok = 1;

    char *p = line;
    while (1) {
        char *and_ptr = strstr(p, "&&");
        char *or_ptr  = strstr(p, "||");
        char *next_op = NULL;
        const char *op = "";

        if (and_ptr && (!or_ptr || and_ptr < or_ptr)) { next_op = and_ptr; op = "&&"; }
        else if (or_ptr)                              { next_op = or_ptr;  op = "||"; }

        if (cmd_count >= MAX_CHAIN) { ok = 0; break; }

        if (next_op) {
            *next_op = '\0';
            commands[cmd_count++] = strdup(p);
            strcpy(operators[op_count++], op);
            p = next_op + 2;
        } else {
            commands[cmd_count++] = strdup(p);
            break;
        }
    }

    /* A blank command ("&& echo x", "echo x &&", "a && && b") is a syntax error;
       nothing runs, like in a real shell. */
    for (int i = 0; ok && i < cmd_count; i++)
        if (is_blank(commands[i])) ok = 0;

    int keep_going = 1;
    if (!ok) {
        fprintf(stderr, "hyzen: syntax error in command chain\n");
        last_status = 2;
    } else {
        for (int i = 0; i < cmd_count && keep_going; i++) {
            if (i == 0 || should_run(last_status, operators[i - 1]))
                keep_going = run_simple(commands[i]);
        }
    }

    for (int i = 0; i < cmd_count; i++) free(commands[i]);
    return keep_going;
}

int should_run(int prev_status, const char *op) {
    if (strcmp(op, "&&") == 0) return prev_status == 0;
    if (strcmp(op, "||") == 0) return prev_status != 0;
    return 1;
}

/* ---------- pipelines ---------- */

int pipeIt(char *line) {
    char *comms[MAX_STAGES];
    char **stage_args[MAX_STAGES];
    pid_t pids[MAX_STAGES];
    int position = 0;
    int pipe_chars = 0;

    for (int i = 0; line[i]; i++)
        if (line[i] == '|') pipe_chars++;

    char *save = NULL;
    for (char *comm = strtok_r(line, PIPE_DELIM, &save); comm != NULL;
         comm = strtok_r(NULL, PIPE_DELIM, &save)) {
        if (position >= MAX_STAGES) {
            fprintf(stderr, "hyzen: too many commands in pipeline\n");
            last_status = 2;
            return 1;
        }
        comms[position++] = comm;
    }

    /* "ls |", "| cat" and "a | | b" are syntax errors. */
    int syntax_ok = (position == pipe_chars + 1);
    int stages = 0;
    for (int i = 0; i < position; i++) {
        stage_args[i] = tokenize(comms[i]);
        stages++;
        if (stage_args[i][0] == NULL) syntax_ok = 0;
    }
    if (!syntax_ok) {
        fprintf(stderr, "hyzen: syntax error near '|'\n");
        last_status = 2;
        for (int i = 0; i < stages; i++) free(stage_args[i]);
        return 1;
    }

    int fd[MAX_STAGES][2];
    for (int i = 0; i < stages - 1; i++) {
        if (pipe(fd[i]) < 0) {
            perror("pipe");
            for (int j = 0; j < i; j++) { close(fd[j][0]); close(fd[j][1]); }
            for (int j = 0; j < stages; j++) free(stage_args[j]);
            last_status = 1;
            return 1;
        }
    }

    fflush(stdout);   /* don't let children inherit unflushed output */
    int started = 0;
    for (int i = 0; i < stages; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            break;
        }
        if (pid == 0) {
            if (i > 0)          dup2(fd[i - 1][0], STDIN_FILENO);
            if (i < stages - 1) dup2(fd[i][1], STDOUT_FILENO);
            for (int j = 0; j < stages - 1; j++) {
                close(fd[j][0]);
                close(fd[j][1]);
            }

            /* Builtins in a pipeline run in the child (so "help | grep x" works). */
            if (is_builtin(stage_args[i][0])) {
                execute(stage_args[i]);
                fflush(stdout);
                _exit(last_status);
            }
            execvp(stage_args[i][0], stage_args[i]);
            fprintf(stderr, "hyzen: %s: %s\n", stage_args[i][0], strerror(errno));
            _exit(127);
        }
        pids[started++] = pid;
    }

    for (int i = 0; i < stages - 1; i++) {
        close(fd[i][0]);
        close(fd[i][1]);
    }

    int final_status = 1;
    for (int i = 0; i < started; i++) {
        int wstatus;
        waitpid(pids[i], &wstatus, 0);
        if (i == stages - 1) final_status = status_from_wait(wstatus);   /* status of last stage */
    }
    last_status = (started == stages) ? final_status : 1;

    for (int i = 0; i < stages; i++) free(stage_args[i]);
    return 1;
}

/* ---------- tokenizer ---------- */

char **tokenize(char *line) {
    int bufferSize = 64;
    char **tokens = malloc(sizeof(char *) * bufferSize);
    int position = 0;

    if (!tokens) {
        perror("Allocation error!");
        exit(EXIT_FAILURE);
    }

    char *save = NULL;
    char *token = strtok_r(line, TOK_DELIM, &save);
    while (token != NULL) {
        tokens[position++] = token;

        if (position >= bufferSize) {
            bufferSize += 64;
            char **bigger = realloc(tokens, sizeof(char *) * bufferSize);
            if (!bigger) {
                free(tokens);
                perror("Allocation error!");
                exit(EXIT_FAILURE);
            }
            tokens = bigger;
        }

        token = strtok_r(NULL, TOK_DELIM, &save);
    }
    tokens[position] = NULL;
    return tokens;
}

/* ---------- builtins and external commands ---------- */

static int is_command_available(const char *cmd) {
    char check_cmd[256];
    snprintf(check_cmd, sizeof(check_cmd), "command -v %s > /dev/null 2>&1", cmd);
    return system(check_cmd) == 0;
}

/* Returns 0 if the shell should exit, 1 otherwise. Sets last_status. */
int execute(char **args) {
    if (args[0] == NULL) return 1;

    if (strcmp(args[0], "exit") == 0) return shell_exit(args);

    if (strcmp(args[0], "cd") == 0) {
        if (args[1] == NULL) {
            fprintf(stderr, "hyzen: expected argument to \"cd\"\n");
            last_status = 1;
        } else if (chdir(args[1]) != 0) {
            perror("hyzen");
            last_status = 1;
        } else {
            last_status = 0;
        }
        return 1;
    }

    if (strcmp(args[0], "help") == 0) {
        printf("HYZEN Shell - available commands:\n");
        printf("  cd <dir>        Change directory\n");
        printf("  help            Show this help message\n");
        printf("  exit [n]        Exit the shell with status n\n");
        printf("  echo <text>     Print text to terminal\n");
        printf("  hystat <app>    Show app's resource usage (PID, CPU, MEM, etc)\n");
        printf("  All other Linux commands via execvp()\n");
        last_status = 0;
        return 1;
    }

    if (strcmp(args[0], "echo") == 0) {
        for (int i = 1; args[i] != NULL; i++) {
            printf("%s", args[i]);
            if (args[i + 1] != NULL) printf(" ");
        }
        printf("\n");
        last_status = 0;
        return 1;
    }

    if (strcmp(args[0], "hystat") == 0) {
        last_status = 1;
        if (args[1] == NULL) {
            fprintf(stderr, "hyzen: expected argument to \"hystat\"\n");
        } else if (!safe_name(args[1])) {
            fprintf(stderr, "hyzen: invalid program name\n");
        } else if (!is_command_available(args[1])) {
            fprintf(stderr, "hyzen: '%s' is not installed or not in PATH.\n", args[1]);
        } else {
            char command[256];
            snprintf(command, sizeof(command),
                     "ps -C %s -o pid,pcpu,pmem,etime,thcount", args[1]);
            fflush(stdout);
            int rc = system(command);
            last_status = (rc != -1 && WIFEXITED(rc)) ? WEXITSTATUS(rc) : 1;
        }
        return 1;
    }

    fflush(stdout);   /* keep output ordered and avoid duplicating buffers in the child */
    pid_t cpid = fork();
    if (cpid < 0) {
        perror("Fork Failed!");
        last_status = 1;
    } else if (cpid == 0) {
        execvp(args[0], args);
        fprintf(stderr, "hyzen: %s: %s\n", args[0], strerror(errno));
        _exit(127);
    } else {
        int wstatus;
        waitpid(cpid, &wstatus, WUNTRACED);
        last_status = status_from_wait(wstatus);
    }

    return 1;
}

/* exit [n]: leave the shell, with status n (default: status of last command). */
int shell_exit(char **args) {
    if (args[1] != NULL) {
        char *end;
        long n = strtol(args[1], &end, 10);
        if (*end != '\0') {
            fprintf(stderr, "hyzen: exit: numeric argument required\n");
            last_status = 2;
        } else {
            last_status = (int)(n & 0xFF);
        }
    }
    return 0;
}

void startup_banner(void) {
    printf("\033[1;36m");
    printf("=========================================\n");
    printf("           Welcome to HYZEN-Shell        \n");
    printf("         Your shell is now starting      \n");
    printf("=========================================\n");
    printf("\033[0m");
    fflush(stdout);
    sleep(1);
}

int main(int argc, char **argv) {
    /* Non-interactive: ./shell -c "command" */
    if (argc == 3 && strcmp(argv[1], "-c") == 0) {
        char *line = strdup(argv[2]);
        if (!line) return EXIT_FAILURE;
        run_line(line);
        free(line);
        fflush(stdout);
        return last_status;
    }
    if (argc != 1) {
        fprintf(stderr, "usage: %s [-c command]\n", argv[0]);
        return 2;
    }

    if (isatty(STDIN_FILENO)) {
        printf("\033[H\033[2J");   /* clear screen */
        startup_banner();
    }
    loop();
    fflush(stdout);
    return last_status;
}
