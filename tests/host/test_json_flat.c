/* sapp_remote's JSON: values from a flat request object, and escaped strings for answers. */
#include "json_flat.h"
#include <string.h>
#include "t.h"

#define S(x) x, strlen(x)

int main(void)
{
    char v[64];
    CHECK(jf_string(S("{\"password\":\"hunter2!\"}"), "password", v, sizeof(v)) && !strcmp(v, "hunter2!"));
    CHECK(jf_string(S(" { \"token\" : true , \"password\" : \"a b\\\"c\\\\d\\/e\" } "), "password", v, sizeof(v)) &&
          !strcmp(v, "a b\"c\\d/e"));
    CHECK(jf_string(S("{\"name\":\"\\u0041pp\"}"), "name", v, sizeof(v)) && !strcmp(v, "App"));
    CHECK(jf_bool(S("{\"password\":\"x\",\"token\":true}"), "token") == 1);
    CHECK(jf_bool(S("{\"token\":false}"), "token") == 0);
    CHECK(jf_bool(S("{\"token\":\"true\"}"), "token") == -1);
    CHECK(jf_bool(S("{}"), "token") == -1);
    /* Numbers: JSON's grammar only; a string of digits is not a number. */
    double d = 0;
    CHECK(jf_number(S("{\"lat\":41.8236,\"lon\":-71.4222}"), "lon", &d) && d == -71.4222);
    CHECK(jf_number(S("{\"a\": 0 }"), "a", &d) && d == 0);
    CHECK(jf_number(S("{\"a\":-0.5e2}"), "a", &d) && d == -50);
    CHECK(jf_number(S("{\"a\":1E+3,\"b\":true}"), "a", &d) && d == 1000);
    CHECK(jf_number(S("{\"t\":1796428800}"), "t", &d) && d == 1796428800.0);
    CHECK(!jf_number(S("{\"a\":\"5\"}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":01}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":1.}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":.5}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":+5}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":1e}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":1.2.3}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":true}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":null}"), "a", &d));
    CHECK(!jf_number(S("{\"b\":5}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":5,\"a\":6}"), "a", &d));
    CHECK(!jf_number(S("{\"a\":1234567890123456789012345678901234567890}"), "a", &d));
    /* Other values around it are skipped, nested ones too. */
    CHECK(jf_string(S("{\"a\":[1,-2.5e3,{\"b\":null}],\"c\":{\"d\":[]},\"name\":\"x\"}"), "name", v, sizeof(v)) &&
          !strcmp(v, "x"));
    CHECK(jf_string(S("{\"a\":{\"name\":\"inner\"},\"name\":\"outer\"}"), "name", v, sizeof(v)) && !strcmp(v, "outer"));
    CHECK(!jf_string(S("{\"a\":{\"name\":\"inner\"}}"), "name", v, sizeof(v)) && v[0] == 0);
    /* Refused: not an object, broken, trailing text, a key twice, not a string, too long,
     * outside ASCII, a NUL, a raw control character. */
    CHECK(!jf_string(S("[\"name\",\"x\"]"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"x\""), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"x\"} x"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"x\",\"name\":\"y\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":5}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"0123456789\"}"), "name", v, 10));
    CHECK(jf_string(S("{\"name\":\"012345678\"}"), "name", v, 10) && !strcmp(v, "012345678"));
    CHECK(!jf_string(S("{\"name\":\"caf\\u00e9\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"caf\xc3\xa9\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"a\\u0000b\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"a\tb\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"name\":\"a\\qb\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S("{\"x\":tru,\"name\":\"a\"}"), "name", v, sizeof(v)));
    CHECK(!jf_string(S(""), "name", v, sizeof(v)));
    /* Deep nesting is refused, not followed. */
    char deep[200] = "{\"a\":";
    for (int i = 0; i < 40; i++) {
        strcat(deep, "[");
    }
    CHECK(!jf_string(S(deep), "name", v, sizeof(v)));
    /* A key longer than any we look for is skipped. */
    CHECK(jf_string(S("{\"a_very_long_key_name_that_is_longer_than_31\":1,\"name\":\"z\"}"), "name", v, sizeof(v)) &&
          !strcmp(v, "z"));

    char e[32];
    CHECK(jf_escape("say \"hi\"\\\n", e, sizeof(e)) && !strcmp(e, "say \\\"hi\\\"\\\\\\u000a"));
    CHECK(!jf_escape("0123456789", e, 10) && !strcmp(e, "012345678"));
    CHECK(jf_escape("", e, 1) && e[0] == 0);
    return DONE();
}
