/* sapp_gfx/touch_origin.h: which presses count as a finger on the panel */
#include <stdio.h>
#include <string.h>
#include "touch_origin.h"

static int fails;
/* One letter for each read: P p pressed, R r released; capitals from the panel, small ones injected. Is the press that ends last a real one? */
static void t(const char *reads, bool real)
{
    touch_origin_t o = {0};
    for (const char *c = reads; *c; c++) {
        touch_origin_read(&o, *c == 'P' || *c == 'p', *c == 'p' || *c == 'r');
    }
    if (o.real != real) {
        printf("FAIL %s: %s\n", reads, o.real ? "real" : "injected");
        fails++;
    }
}

int main(void)
{
    t("", false);
    t("RRR", false);
    t("PR", true);
    t("RPPPR", true);
    t("pr", false);
    t("ppppr", false);
    t("prPR", true);        /* a finger after an injected tap */
    t("PRpr", false);       /* and the other way round */
    t("PPppr", false);      /* injected into a press that a finger began */
    t("PPr", false);        /* ... only its release */
    t("PPpPPR", false);     /* ... only for a moment */
    t("ppPPR", false);      /* a finger comes to an injected press */
    t("ppR", false);        /* gfx_inject_cancel(): the panel's "no touch" ends it */
    t("ppRPR", true);
    t("PRr", false);
    printf("test_touch_origin: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
