/* A tiny assert harness for the host tests: CHECK() counts, DONE() sets the exit code. */
#pragma once
#include <stdio.h>
static int t_fails, t_checks;
#define CHECK(c) do { t_checks++; if (!(c)) { t_fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define DONE(name) do { printf("%s: %d checks, %d failed\n", name, t_checks, t_fails); return t_fails ? 1 : 0; } while (0)
