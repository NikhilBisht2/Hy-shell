CC      ?= gcc
CFLAGS  ?= -std=gnu11 -O2 -g -Wall -Wextra -Wpedantic
CFLAGS  += $(EXTRA_CFLAGS)
LDLIBS  = -lreadline

.PHONY: all test asan coverage clean

all: shell

shell: shell.c
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)

# Run the test suite against the normal build
test: shell
	bash tests/run_tests.sh ./shell

# Build with AddressSanitizer + UndefinedBehaviorSanitizer and run the same tests
asan: shell.c
	$(CC) -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer shell.c -o shell-asan $(LDLIBS)
	bash tests/run_tests.sh ./shell-asan

# Line coverage of shell.c (gcov)
coverage: shell.c
	rm -f shell-cov *.gcda *.gcno *.gcov
	$(CC) -std=gnu11 -O0 -g --coverage shell.c -o shell-cov $(LDLIBS)
	bash tests/run_tests.sh ./shell-cov
	gcov -b shell-cov-shell.gcda | sed -n '1,5p'

clean:
	rm -f shell shell-asan shell-cov *.gcda *.gcno *.gcov
