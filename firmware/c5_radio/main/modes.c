/* Radio modes and SPI modules of the C5 radio service (modes.h). */
#include <stddef.h>
#include "modes.h"

static const c5r_mode_t *s_running;

uint32_t c5r_modes_init(svc_t *s)
{
    uint32_t caps = 0;
    s_running = NULL;
    for (const c5r_mode_t *const *m = c5r_modes; *m; m++) {
        caps |= (*m)->cap;
        if ((*m)->init) {
            (*m)->init(s);
        }
    }
    for (const c5r_module_t *const *m = c5r_modules; *m; m++) {
        if ((*m)->probe && !(*m)->probe()) {
            continue;
        }
        caps |= (*m)->cap;
        if ((*m)->init) {
            (*m)->init(s);
        }
    }
    return caps;
}

int c5r_set_mode(svc_t *s, uint8_t mode)
{
    /* The service core counts the C5 as idle after any error (svc_platform_t.set_mode), so the
     * running mode stops even when the next one is missing or fails to start. */
    if (s_running) {
        const c5r_mode_t *was = s_running;
        s_running = NULL;       /* its handlers answer SRP_ERR_MODE from here on */
        was->stop(s);
    }
    if (mode == SRP_MODE_IDLE) {
        return SRP_OK;
    }
    const c5r_mode_t *next = NULL;
    for (const c5r_mode_t *const *m = c5r_modes; *m && !next; m++) {
        if ((*m)->mode == mode) {
            next = *m;
        }
    }
    if (!next) {
        return SRP_ERR_UNSUPPORTED;     /* a mode this firmware was built without */
    }
    int rc = next->start(s);
    if (rc == SRP_OK) {
        s_running = next;
    }
    return rc;
}

bool c5r_mode_running(uint8_t mode)
{
    return s_running && s_running->mode == mode;
}
