/* sapp_net/net_pick.c: which of two Wi-Fi radios carries the saved network. */
#include <string.h>
#include "net_pick.h"
#include "t.h"

static np_t P;

static void setup(np_pick_t pick, np_radio_t learned, bool x_ok)
{
    np_init(&P);
    P.pick = pick;
    P.learned = learned;
    P.c6_ok = true;
    P.x_ok = x_ok;
}

#define JOINS(a) ((a) & (NP_C6_JOIN | NP_X_JOIN | NP_C6_LEAVE | NP_X_LEAVE))

/* When to look for another saved network. */
static void test_search_due(void)
{
    setup(NP_AUTO, NP_NONE, true);                      /* a C5 is registered, but not plugged in */
    np_start(&P, 0, false);
    CHECK(!np_search_due(&P, false, NP_SEARCH_ALONE_MS - 1));   /* the C6 still tries */
    CHECK(np_slow(&P, false));
    CHECK(np_search_due(&P, false, NP_SEARCH_ALONE_MS));        /* on the network, without an address: it never gives up */
    np_c6_lost(&P, 12000, true);
    CHECK(P.x_on && !np_hopeless(&P));                  /* the C5 counts as trying */
    CHECK(np_search_due(&P, false, 12000) && !np_search_due(&P, true, 12000));
    CHECK(np_search_due(&P, true, NP_SEARCH_MS));       /* one that is there had its time too */
    np_c6_up(&P, 50000, true);
    CHECK(!np_search_due(&P, false, NP_SEARCH_MS));
    np_stop(&P);
    CHECK(!np_search_due(&P, false, NP_SEARCH_MS));
}

static void test_no_second_radio(void)
{
    setup(NP_AUTO, NP_NONE, false);
    CHECK(JOINS(np_start(&P, 0, true)) == NP_C6_JOIN);
    CHECK(JOINS(np_replan(&P, 60000)) == 0);            /* never anything else */
    CHECK(JOINS(np_c6_lost(&P, 61000, false)) == 0);
    CHECK(!P.x_on && P.c6_on);
    CHECK(!np_hopeless(&P));                            /* no AP yet: the C6 keeps its retries */
    CHECK(JOINS(np_c6_lost(&P, 62000, true)) == 0);
    CHECK(np_hopeless(&P));                             /* net_connect gives up as before */
    np_c6_up(&P, 70000, true);
    CHECK(np_active(&P) == NP_C6 && !np_hopeless(&P));
}

static void test_c6_first_then_x_after_wait(void)
{
    setup(NP_AUTO, NP_C6, true);
    CHECK(JOINS(np_start(&P, 1000, false)) == NP_C6_JOIN);
    CHECK(JOINS(np_replan(&P, 1000 + NP_C6_ALONE_MS - 1)) == 0);
    CHECK(JOINS(np_replan(&P, 1000 + NP_C6_ALONE_MS)) == NP_X_JOIN);
    CHECK(P.c6_on && P.x_on);
    unsigned a = np_x_up(&P, 20000, true);
    CHECK(np_active(&P) == NP_X);
    CHECK(a & NP_CARRIER && a & NP_LEARN && P.learned == NP_X);
    CHECK(JOINS(a) == NP_C6_LEAVE);                     /* the C6 stops trying */
    CHECK(np_c6_up(&P, 20500, true) == 0);              /* a late address is ignored */
    CHECK(np_active(&P) == NP_X);
}

static void test_c6_carries_and_x_covers_an_outage(void)
{
    setup(NP_AUTO, NP_C6, true);
    np_start(&P, 0, false);
    unsigned a = np_c6_up(&P, 3000, true);
    CHECK(np_active(&P) == NP_C6 && (a & NP_CARRIER) && !(a & NP_LEARN));
    CHECK(JOINS(np_replan(&P, 60000)) == 0 && !P.x_on);
    CHECK(JOINS(np_c6_up(&P, 100000, false)) == 0);     /* a blip: the C6 retries alone first */
    CHECK(np_active(&P) == NP_NONE && P.carrier == NP_C6 && P.down);
    CHECK(JOINS(np_replan(&P, 100000 + NP_DOWN_GRACE_MS - 1)) == 0);
    CHECK(JOINS(np_replan(&P, 100000 + NP_DOWN_GRACE_MS)) == NP_X_JOIN);
    a = np_c6_up(&P, 106000, true);                     /* the C6 came back first */
    CHECK(np_active(&P) == NP_C6 && JOINS(a) == NP_X_LEAVE && !P.down);
    CHECK(np_x_up(&P, 106100, true) == 0 && np_active(&P) == NP_C6);
}

static void test_outage_won_by_x(void)
{
    setup(NP_AUTO, NP_C6, true);
    np_start(&P, 0, false);
    np_c6_up(&P, 3000, true);
    np_c6_up(&P, 10000, false);
    CHECK(JOINS(np_c6_lost(&P, 11000, false)) == NP_X_JOIN);   /* gave up or no network: no grace */
    unsigned a = np_x_up(&P, 14000, true);
    CHECK(np_active(&P) == NP_X && (a & NP_LEARN) && JOINS(a) == NP_C6_LEAVE);
}

static void test_no_network_on_c6_joins_x_at_once(void)
{
    setup(NP_AUTO, NP_NONE, true);
    np_start(&P, 0, false);
    CHECK(JOINS(np_c6_lost(&P, 2500, false)) == NP_X_JOIN);
    CHECK(!np_hopeless(&P));
    CHECK(JOINS(np_c6_lost(&P, 6000, true)) == 0);            /* again: nothing new */
    np_x_up(&P, 7000, true);
    CHECK(np_active(&P) == NP_X && !P.c6_on);
}

static void test_fresh_network_races_and_c6_wins_while_settling(void)
{
    setup(NP_AUTO, NP_NONE, true);
    CHECK(JOINS(np_start(&P, 0, true)) == (NP_C6_JOIN | NP_X_JOIN));
    unsigned a = np_x_up(&P, 4000, true);
    CHECK(np_active(&P) == NP_X && JOINS(a) == 0);     /* the C6 may still win */
    a = np_c6_up(&P, 8000, true);
    CHECK(np_active(&P) == NP_C6 && JOINS(a) == NP_X_LEAVE && (a & NP_LEARN) && P.learned == NP_C6);
}

static void test_race_ends_on_x(void)
{
    setup(NP_AUTO, NP_X, true);
    CHECK(JOINS(np_start(&P, 0, false)) == (NP_C6_JOIN | NP_X_JOIN));  /* learned X: both */
    unsigned a = np_x_up(&P, 4000, true);
    CHECK(np_active(&P) == NP_X && !(a & NP_LEARN));                   /* already learned */
    CHECK(JOINS(np_replan(&P, NP_SETTLE_MS - 1)) == 0);
    CHECK(JOINS(np_replan(&P, NP_SETTLE_MS)) == NP_C6_LEAVE);
    CHECK(np_c6_up(&P, NP_SETTLE_MS + 10, true) == 0 && np_active(&P) == NP_X);
}

static void test_x_outage(void)
{
    setup(NP_AUTO, NP_X, true);
    np_start(&P, 0, false);
    np_x_up(&P, 3000, true);
    np_replan(&P, NP_SETTLE_MS);                        /* the C6 left */
    CHECK(!P.c6_on);
    CHECK(JOINS(np_x_up(&P, 50000, false)) == 0);
    CHECK(JOINS(np_replan(&P, 50000 + NP_DOWN_GRACE_MS)) == NP_C6_JOIN);
    CHECK(P.x_on);                                      /* the other radio keeps trying */
    unsigned a = np_x_up(&P, 56000, true);              /* and came back first */
    CHECK(np_active(&P) == NP_X && JOINS(a) == NP_C6_LEAVE);
    np_x_up(&P, 70000, false);
    np_replan(&P, 70000 + NP_DOWN_GRACE_MS);
    a = np_c6_up(&P, 78000, true);                      /* this time the C6 was first */
    CHECK(np_active(&P) == NP_C6 && JOINS(a) == NP_X_LEAVE && (a & NP_LEARN));
}

static void test_pins(void)
{
    setup(NP_PIN_X, NP_NONE, true);
    CHECK(JOINS(np_start(&P, 0, true)) == NP_X_JOIN);
    CHECK(JOINS(np_replan(&P, 60000)) == 0);
    unsigned a = np_x_up(&P, 5000, true);
    CHECK(np_active(&P) == NP_X && !(a & NP_LEARN));   /* pins do not teach */
    np_x_up(&P, 70000, false);
    CHECK(JOINS(np_replan(&P, 90000)) == 0);            /* no failover when pinned */
    P.pick = NP_PIN_C6;
    a = np_replan(&P, 91000);
    CHECK(JOINS(a) == (NP_X_LEAVE | NP_C6_JOIN) && P.carrier == NP_NONE && (a & NP_CARRIER));
    np_c6_up(&P, 95000, true);
    CHECK(np_active(&P) == NP_C6);
    np_c6_up(&P, 99000, false);
    CHECK(JOINS(np_c6_lost(&P, 100000, false)) == 0 && JOINS(np_replan(&P, 200000)) == 0);
    CHECK(!np_hopeless(&P));                            /* pinned, no AP: the C6 still retries */
    CHECK(JOINS(np_c6_lost(&P, 201000, true)) == 0 && np_hopeless(&P));

    setup(NP_PIN_X, NP_NONE, false);                    /* pinned to a radio the app lacks: the C6 */
    CHECK(JOINS(np_start(&P, 0, true)) == NP_C6_JOIN);

    setup(NP_AUTO, NP_C6, true);                        /* auto to pinned while the C6 carries */
    np_start(&P, 0, false);
    np_c6_up(&P, 2000, true);
    P.pick = NP_PIN_X;
    CHECK(JOINS(np_replan(&P, 3000)) == (NP_C6_LEAVE | NP_X_JOIN) && np_active(&P) == NP_NONE);
}

static void test_c6_down_for_good(void)
{
    setup(NP_AUTO, NP_C6, true);
    P.c6_ok = false;
    CHECK(JOINS(np_start(&P, 0, false)) == NP_X_JOIN);
    np_x_up(&P, 3000, true);
    CHECK(np_active(&P) == NP_X);

    setup(NP_AUTO, NP_C6, true);                        /* the C6's link fails while it carries */
    np_start(&P, 0, false);
    np_c6_up(&P, 2000, true);
    P.c6_ok = false;
    CHECK(JOINS(np_replan(&P, 3000)) == (NP_C6_LEAVE | NP_X_JOIN));

    setup(NP_PIN_C6, NP_NONE, true);                    /* pinned to a dead C6: nothing to wait for */
    P.c6_ok = false;
    CHECK(JOINS(np_start(&P, 0, false)) == 0 && np_hopeless(&P));
}

static void test_stop_and_restart(void)
{
    setup(NP_AUTO, NP_X, true);
    np_start(&P, 0, false);
    np_x_up(&P, 3000, true);
    unsigned a = np_stop(&P);
    CHECK(JOINS(a) == (NP_C6_LEAVE | NP_X_LEAVE) && P.carrier == NP_NONE && (a & NP_CARRIER));
    CHECK(JOINS(np_replan(&P, 100000)) == 0);
    CHECK(np_x_up(&P, 100500, true) == 0 && np_active(&P) == NP_NONE);   /* stale: ignored */
    CHECK(!np_hopeless(&P));
    CHECK(JOINS(np_start(&P, 200000, false)) == (NP_C6_JOIN | NP_X_JOIN));
}

static void test_adopt(void)
{
    /* the second radio registers after the C6 already joined */
    setup(NP_AUTO, NP_NONE, true);
    P.c6_on = true;
    P.c6_up = true;
    unsigned a = np_start(&P, 9000, false);
    CHECK(JOINS(a) == 0 && np_active(&P) == NP_C6 && (a & NP_LEARN) && P.learned == NP_C6);

    setup(NP_PIN_X, NP_NONE, true);                     /* ... with the network pinned to it */
    P.c6_on = true;
    P.c6_up = true;
    a = np_start(&P, 9000, false);
    CHECK(JOINS(a) == (NP_C6_LEAVE | NP_X_JOIN) && np_active(&P) == NP_NONE);

    setup(NP_AUTO, NP_NONE, true);                      /* ... while the C6 is still joining */
    P.c6_on = true;
    a = np_start(&P, 9000, false);
    CHECK(JOINS(a) == 0 && P.c6_on && !P.x_on);
}

/* A search of 100 s, asked every second: the next one starts 30 s after its end, not at once. */
static void test_search_again(void)
{
    int64_t next = 0, started = -1, ended = 0;
    int starts = 0;
    for (int64_t t = 1000; t < 600000; t += 1000) {
        bool searching = started >= 0 && t - started < 100000;
        if (started >= 0 && t - started == 100000) {
            ended = t;
        }
        if (np_search_now(&next, t, searching, true)) {
            CHECK(!starts || t - ended >= NP_SEARCH_AGAIN_MS - 1000);
            started = t;
            starts++;
        }
    }
    CHECK(starts == 5);
    CHECK(!np_search_now(&next, 900000, false, false));
    CHECK(np_search_now(&next, 900000, false, true));
}

int main(void)
{
    test_search_due();
    test_no_second_radio();
    test_c6_first_then_x_after_wait();
    test_c6_carries_and_x_covers_an_outage();
    test_outage_won_by_x();
    test_no_network_on_c6_joins_x_at_once();
    test_fresh_network_races_and_c6_wins_while_settling();
    test_race_ends_on_x();
    test_x_outage();
    test_pins();
    test_c6_down_for_good();
    test_stop_and_restart();
    test_adopt();
    test_search_again();
    return DONE();
}
