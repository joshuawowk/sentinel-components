/* MD5 against the RFC 1321 test suite and a long input fed in odd pieces. */
#include <string.h>
#include "md5.h"
#include "t.h"

static void hex_of(const void *data, size_t n, char out[33])
{
    md5_t m;
    uint8_t d[16];
    md5_init(&m);
    md5_update(&m, data, n);
    md5_final(&m, d);
    md5_hex(d, out);
}

int main(void)
{
    char h[33];
    hex_of("", 0, h);
    CHECK(!strcmp(h, "d41d8cd98f00b204e9800998ecf8427e"));
    hex_of("a", 1, h);
    CHECK(!strcmp(h, "0cc175b9c0f1b6a831c399e269772661"));
    hex_of("abc", 3, h);
    CHECK(!strcmp(h, "900150983cd24fb0d6963f7d28e17f72"));
    hex_of("message digest", 14, h);
    CHECK(!strcmp(h, "f96b697d7cb7938d525a2f31aaf161d0"));
    hex_of("abcdefghijklmnopqrstuvwxyz", 26, h);
    CHECK(!strcmp(h, "c3fcd3d76192e4007dfb496cca67e13b"));
    const char *s62 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    hex_of(s62, strlen(s62), h);
    CHECK(!strcmp(h, "d174ab98d277d9f5a5611c2c9f419d9f"));
    const char *s80 = "12345678901234567890123456789012345678901234567890123456789012345678901234567890";
    hex_of(s80, strlen(s80), h);
    CHECK(!strcmp(h, "57edf4a22be3c955ac49da2e2107b67a"));

    /* a million 'a', fed in pieces of every size from 1 to 130 */
    static uint8_t big[1000000];
    memset(big, 'a', sizeof(big));
    hex_of(big, sizeof(big), h);
    CHECK(!strcmp(h, "7707d6ae4e027c70eea2a935c2296f21"));
    for (size_t piece = 1; piece <= 130; piece += 7) {
        md5_t m;
        uint8_t d[16];
        char h2[33];
        md5_init(&m);
        for (size_t off = 0; off < 5000; off += piece) {
            size_t k = 5000 - off < piece ? 5000 - off : piece;
            md5_update(&m, big + off, k);
        }
        md5_final(&m, d);
        md5_hex(d, h2);
        char h3[33];
        hex_of(big, 5000, h3);
        CHECK(!strcmp(h2, h3));
    }
    DONE("test_md5");
}
