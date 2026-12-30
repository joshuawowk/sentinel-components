/* sapp_random() (sapp_core/random.c, shared/sn_drbg.c): the generator itself, that its seed comes from the switched-on noise source and
 * from nowhere else, that the source is on only once and is off again, and that tasks calling at the same time get different numbers. */
#include <string.h>
#include "fake_chip.h"
#include "sapp_auth.h"
#include "sn_drbg.h"
#include "sn_webauth.h"
#include "t.h"

void sapp_random_init(void);

static bool s_on;
static int s_ons, s_offs, s_waited, s_seed_bytes;
static uint8_t s_noise = 1;                 /* what the ADC would bring in */
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { pthread_mutex_init(b, NULL); return b; }
void xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)t; pthread_mutex_lock(s); }
void xSemaphoreGive(SemaphoreHandle_t s) { pthread_mutex_unlock(s); }
void vTaskDelay(TickType_t t) { s_waited += s_on ? (int)t : 0; }
int64_t esp_timer_get_time(void) { return 0; }
void bootloader_random_enable(void) { CHECK(!s_on); s_on = true; s_ons++; s_waited = 0; }
void bootloader_random_disable(void) { CHECK(s_on); s_on = false; s_offs++; }
/* Without the source the chip is taken at its worst here: always the same bytes. */
void esp_fill_random(void *p, size_t n)
{
    if (n == 64) {                          /* the seed */
        CHECK(s_on && s_waited >= 10);
        s_seed_bytes += (int)n;
        memset(p, s_noise, n);
    } else {
        memset(p, 0x5a, n);
    }
}

static bool is(const uint8_t *b, size_t n, const char *hex)
{
    char h[300];
    sn_wa_hex(b, n, h);
    return !strcmp(h, hex);
}

#define THREADS 8
#define DRAWS 200
static uint8_t s_got[THREADS][DRAWS][16];
static void *draw(void *arg)
{
    for (int i = 0; i < DRAWS; i++) {
        sapp_random(((uint8_t (*)[16])arg)[i], 16);
    }
    return NULL;
}

int main(void)
{
    /* NIST CAVP, HMAC_DRBG SHA-256 without reseeding, count 0: entropy input and nonce, and the second 128 bytes. */
    uint8_t seed[64], out[128];
    CHECK(sn_wa_unhex("ca851911349384bffe89de1cbdc46e6831e44d34a4fb935ee285dd14b71a7488659ba96c601dc69fc902940805ec0ca8", seed, 48));
    sn_drbg_t d;
    sn_drbg_init(&d, seed, 48);
    sn_drbg_fill(&d, out, 128, NULL, 0);
    sn_drbg_fill(&d, out, 128, NULL, 0);
    CHECK(is(out, 128, "e528e9abf2dece54d47c7e75e5fe302149f817ea9fb4bee6f4199697d04d5b89d54fbb978a15b5c443c9ec21036d2460b6f73ebad0dc2aba6e624abf"
                       "07745bc107694bb7547bb0995f70de25d6b29e2d3011bb19d27676c07162c8b5ccde0668961df86803482cb37ed6d5c0bb8d50cf1f50d476aa0458bd"
                       "aba806f48be9dcb8"));
    /* With additional input, against a second implementation (Python's hmac). */
    uint8_t add[32];
    for (int i = 0; i < 64; i++) {
        seed[i] = (uint8_t)i;
    }
    for (int i = 0; i < 32; i++) {
        add[i] = (uint8_t)(100 + i);
    }
    sn_drbg_init(&d, seed, 64);
    sn_drbg_fill(&d, out, 16, add, 32);
    CHECK(is(out, 16, "d122d180dd3b1ec54a06a8ff36b83c58"));
    sn_drbg_fill(&d, out, 45, add, 32);
    CHECK(is(out, 45, "6381114f09eec33c621c1befcd14a27150f5661227580a258b424546d873339ac52fc23bd611c1031762089927"));

    /* Eight tasks at once, before anything was seeded: one seed, with the source on, and never the same number twice. */
    pthread_t t[THREADS];
    for (int i = 0; i < THREADS; i++) {
        pthread_create(&t[i], NULL, draw, s_got[i]);
    }
    for (int i = 0; i < THREADS; i++) {
        pthread_join(t[i], NULL);
    }
    CHECK(s_ons == 1 && s_offs == 1 && !s_on && s_seed_bytes == 64);
    int same = 0;
    for (int i = 1; i < THREADS * DRAWS; i++) {
        for (int j = 0; j < i; j++) {
            same += !memcmp(s_got[i / DRAWS][i % DRAWS], s_got[j / DRAWS][j % DRAWS], 16);
        }
    }
    CHECK(same == 0);
    /* The start of the app after that: nothing is switched on again. */
    sapp_random_init();
    CHECK(s_ons == 1);
    /* Not a byte more than asked for, and none left out. */
    uint8_t b[72];
    for (size_t n = 0; n <= 70; n++) {
        memset(b, 0, sizeof(b));
        sapp_random(b + 1, n);
        CHECK(b[0] == 0 && b[n + 1] == 0);
    }
    return DONE();
}
