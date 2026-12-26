/*
 * A failed LVGL assertion ends in __assert_func() with the file and line (sapp_gfx/lvgl_assert.h), and not in
 * LVGL's own while(1);, which froze CCTV Monitor with the screen locked and no trace. Each case runs in a child
 * process that an alarm ends after 5 s, so without the handler the test fails and does not hang.
 */
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lvgl.h"
#include "t.h"

static void null_child(void) { lv_obj_get_child(NULL, 0); }
static void null_label(void) { lv_label_set_text(NULL, "x"); }
static void fine(void) { lv_obj_get_child(lv_screen_active(), 0); }

/* Runs fn in a child. Returns the signal that ended it (0: it went through); err gets its stderr. */
static int run(void (*fn)(void), char *err, size_t n)
{
    int p[2];
    fflush(stdout);
    if (pipe(p)) {
        abort();
    }
    pid_t pid = fork();
    if (!pid) {
        signal(SIGABRT, SIG_DFL);
        signal(SIGALRM, SIG_DFL);
        dup2(p[1], 2);
        alarm(5);
        fn();
        _exit(0);
    }
    close(p[1]);
    size_t got = 0;
    ssize_t r;
    while (got < n - 1 && (r = read(p[0], err + got, n - 1 - got)) > 0) {
        got += (size_t)r;
    }
    err[got] = 0;
    close(p[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFSIGNALED(st) ? WTERMSIG(st) : 0;
}

int main(void)
{
    lv_init();
    lv_display_create(320, 240);
    char err[512];
    CHECK(run(fine, err, sizeof(err)) == 0);
    CHECK(run(null_child, err, sizeof(err)) == SIGABRT);
    CHECK(strstr(err, "assert failed: LVGL ") && strstr(err, "lv_obj_tree.c:"));
    CHECK(run(null_label, err, sizeof(err)) == SIGABRT);
    CHECK(strstr(err, "lv_label.c:"));
    lv_deinit();
    return DONE();
}
