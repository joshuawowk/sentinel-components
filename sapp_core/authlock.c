/* sapp_core/authlock.c: the per-source app-password lockout (sapp_authlock.h). */
#include <string.h>
#include "sapp_authlock.h"

void sapp_al_init(sapp_authlock_t *l)
{
    memset(l, 0, sizeof(*l));
}

static bool same(const sapp_auth_src_t *a, const sapp_auth_src_t *b)
{
    return a->kind == b->kind && !memcmp(a->id, b->id, sizeof(a->id));
}

static int find(const sapp_authlock_t *l, const sapp_auth_src_t *src)
{
    for (int i = 0; i < SAPP_AL_SOURCES; i++) {
        if (l->s[i].seen_us && same(&l->s[i].src, src)) {
            return i;
        }
    }
    return -1;
}

int sapp_al_retry_s(const sapp_authlock_t *l, const sapp_auth_src_t *src, int64_t now_us)
{
    int i = find(l, src);
    if (i < 0 || now_us >= l->s[i].blocked_until_us) {
        return 0;
    }
    return (int)((l->s[i].blocked_until_us - now_us + 999999) / 1000000);
}

/* A slot for a new source: a free one, else the oldest not blocked, else the oldest. */
static int take(sapp_authlock_t *l, int64_t now_us)
{
    int oldest = 0, oldest_free = -1;
    for (int i = 0; i < SAPP_AL_SOURCES; i++) {
        const sapp_al_slot_t *s = &l->s[i];
        if (!s->seen_us) {
            return i;
        }
        if (s->seen_us < l->s[oldest].seen_us) {
            oldest = i;
        }
        if (now_us >= s->blocked_until_us && (oldest_free < 0 || s->seen_us < l->s[oldest_free].seen_us)) {
            oldest_free = i;
        }
    }
    return oldest_free >= 0 ? oldest_free : oldest;
}

bool sapp_al_fail(sapp_authlock_t *l, const sapp_auth_src_t *src, int64_t now_us)
{
    if (now_us < 1) {
        now_us = 1;
    }
    int i = find(l, src);
    if (i < 0) {
        i = take(l, now_us);
        memset(&l->s[i], 0, sizeof(l->s[i]));
        l->s[i].src = *src;
    }
    sapp_al_slot_t *s = &l->s[i];
    s->seen_us = now_us;
    s->fail_us[s->next] = now_us;
    s->next = (s->next + 1) % SAPP_AL_FAILS;
    int recent = 0;
    for (int k = 0; k < SAPP_AL_FAILS; k++) {
        recent += s->fail_us[k] && now_us - s->fail_us[k] < SAPP_AL_WINDOW_US;
    }
    if (recent < SAPP_AL_FAILS) {
        return false;
    }
    s->blocked_until_us = now_us + SAPP_AL_BLOCK_US;
    memset(s->fail_us, 0, sizeof(s->fail_us));
    s->next = 0;
    return true;
}

void sapp_al_ok(sapp_authlock_t *l, const sapp_auth_src_t *src)
{
    int i = find(l, src);
    if (i >= 0) {
        memset(l->s[i].fail_us, 0, sizeof(l->s[i].fail_us));
        l->s[i].next = 0;
    }
}
