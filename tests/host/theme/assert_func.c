/* Host stand-in for ESP-IDF's __assert_func(), which panics: the same words on stderr, then abort(). */
#include <stdio.h>
#include <stdlib.h>

void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    fprintf(stderr, "assert failed: %s %s:%d (%s)\n", func, file, line, expr);
    abort();
}
