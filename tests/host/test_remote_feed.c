/* sapp_remote's phone position and alert ring (remote_feed.c). */
#include "remote_feed.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "json_flat.h"
#include "t.h"

#define S(x) x, strlen(x)

int main(void)
{
    rf_fix_t f;
    /* A fix: required values, optional ones absent or null. */
    CHECK(rf_fix_parse(S("{\"lat\":41.8236,\"lon\":-71.4222,\"acc_m\":12.5,\"time\":1796428800}"), &f));
    CHECK(f.lat == 41.8236 && f.lon == -71.4222 && f.acc_m == 12.5f && f.time == 1796428800u);
    CHECK(isnan(f.alt_m) && isnan(f.speed_mps) && isnan(f.course_deg));
    CHECK(rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":0,\"time\":1700000000,\"alt_m\":12,\"speed_mps\":null,"
                         "\"course_deg\":359.5}"), &f));
    CHECK(f.alt_m == 12.0f && isnan(f.speed_mps) && f.course_deg == 359.5f);
    /* Edges in, beyond them out. */
    CHECK(rf_fix_parse(S("{\"lat\":-90,\"lon\":180,\"acc_m\":100000,\"time\":4000000000}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":90.0001,\"lon\":0,\"acc_m\":1,\"time\":1796428800}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":-180.5,\"acc_m\":1,\"time\":1796428800}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":-1,\"time\":1796428800}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":1,\"time\":1600000000}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":1,\"time\":1796428800,\"speed_mps\":-2}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":1,\"time\":1796428800,\"course_deg\":361}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":1,\"time\":1796428800,\"alt_m\":\"high\"}"), &f));
    /* Missing or wrong kinds. */
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"time\":1796428800}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":\"0\",\"lon\":0,\"acc_m\":1,\"time\":1796428800}"), &f));
    CHECK(!rf_fix_parse(S("{\"lat\":0,\"lon\":0,\"acc_m\":1,\"time\":1796428800"), &f));
    CHECK(!rf_fix_parse(S(""), &f));

    /* jf_absent: absent or null in a well-formed object only. */
    CHECK(jf_absent(S("{\"a\":1}"), "b") && jf_absent(S("{\"b\":null}"), "b") && jf_absent(S("{}"), "b"));
    CHECK(!jf_absent(S("{\"b\":0}"), "b") && !jf_absent(S("{\"a\":1"), "b") && !jf_absent(S("[1]"), "b") &&
          !jf_absent(S(""), "b") && !jf_absent(S("{} x"), "b"));

    /* Alerts: a ring of 16, oldest first, after= filters, the oldest go. */
    static rf_ring_t r;
    static char j[RF_JSON_MAX];
    CHECK(rf_alerts_json(&r, "0a1b2c3d", 0, j, sizeof(j)) && !strcmp(j, "{\"run\":\"0a1b2c3d\",\"seq\":0,\"alerts\":[]}"));
    CHECK(rf_alert_add(&r, 1796428800, "Door", "Front door \"open\"\n") == 1);
    CHECK(rf_alerts_json(&r, "0a1b2c3d", 0, j, sizeof(j)));
    CHECK(!strcmp(j, "{\"run\":\"0a1b2c3d\",\"seq\":1,\"alerts\":[{\"seq\":1,\"time\":1796428800,\"title\":\"Door\","
                     "\"text\":\"Front door \\\"open\\\" \"}]}"));
    CHECK(rf_alerts_json(&r, "0a1b2c3d", 1, j, sizeof(j)) && strstr(j, "\"alerts\":[]"));
    for (int i = 2; i <= 20; i++) {
        char t[16];
        snprintf(t, sizeof(t), "n%d", i);
        CHECK(rf_alert_add(&r, 0, t, "") == (uint32_t)i);
    }
    CHECK(rf_alerts_json(&r, "x", 0, j, sizeof(j)));
    CHECK(strstr(j, "\"seq\":20,\"alerts\":[{\"seq\":5,") && !strstr(j, "\"n4\"") && strstr(j, "\"title\":\"n20\",\"text\":\"\"}]}"));
    CHECK(rf_alerts_json(&r, "x", 18, j, sizeof(j)) && strstr(j, "[{\"seq\":19,") && !strstr(j, "\"n18\""));
    /* Cut at a UTF-8 boundary: 47 ASCII bytes then a 3-byte euro sign leaves 47 bytes. */
    char t[64];
    memset(t, 'a', 47);
    strcpy(t + 47, "\xe2\x82\xac");
    rf_alert_add(&r, 0, t, "");
    CHECK(strlen(r.a[(r.seq - 1) % RF_ALERTS].title) == 47);
    memset(t, 'a', 46);
    strcpy(t + 46, "\xe2\x82\xac");
    rf_alert_add(&r, 0, t, NULL);
    CHECK(strlen(r.a[(r.seq - 1) % RF_ALERTS].title) == 46 && r.a[(r.seq - 1) % RF_ALERTS].text[0] == 0);
    /* Long text, every byte escaped (control characters become spaces first), still fits. */
    char x[300];
    memset(x, '"', sizeof(x) - 1);
    x[sizeof(x) - 1] = 0;
    for (int i = 0; i < RF_ALERTS; i++) {
        rf_alert_add(&r, 4000000000u, x, x);
    }
    CHECK(rf_alerts_json(&r, "ffffffff", 0, j, sizeof(j)) > 0);
    CHECK(rf_alerts_json(&r, "ffffffff", 0, j, 100) == 0);
    return DONE();
}
