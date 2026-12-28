/* The bootloader's menu text (include/gecko_menu.h). */
#include <string.h>
#include "gecko_menu.h"

#define BANNER "Gecko Bootloader v"

void gecko_menu_init(gecko_menu_t *m)
{
    memset(m, 0, sizeof *m);
}

static bool ends(const gecko_menu_t *m, const char *pat)
{
    size_t n = strlen(pat);
    return memcmp(m->tail + sizeof m->tail - n, pat, n) == 0;
}

/* Cuts `pat` (the start of what ended the error text) off its end and reads the code. */
static void close_error(gecko_menu_t *m, const char *pat)
{
    if (!m->in_error) {
        return;
    }
    m->in_error = false;
    size_t n = strlen(pat);
    if (n && m->err_len >= n && !memcmp(m->error_text + m->err_len - n, pat, n)) {
        m->err_len -= (uint8_t)n;
    }
    while (m->err_len && m->error_text[m->err_len - 1] == ' ') {
        m->err_len--;
    }
    m->error_text[m->err_len] = 0;
    for (const char *p = m->error_text; (p = strstr(p, "0x")) != NULL; p += 2) {
        uint32_t v = 0;
        int digits = 0;
        for (const char *q = p + 2; digits < 8; q++, digits++) {
            int d = *q >= '0' && *q <= '9' ? *q - '0' : *q >= 'a' && *q <= 'f' ? *q - 'a' + 10
                    : *q >= 'A' && *q <= 'F' ? *q - 'A' + 10 : -1;
            if (d < 0) {
                break;
            }
            v = v << 4 | (uint32_t)d;
        }
        if (digits) {
            m->has_error = true;
            m->error = v;
            return;
        }
    }
}

static void feed_byte(gecko_menu_t *m, char c)
{
    memmove(m->tail, m->tail + 1, sizeof m->tail - 1);
    m->tail[sizeof m->tail - 1] = c;

    if (m->in_version) {
        if (((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.') && m->ver_len < sizeof m->ver - 1) {
            m->ver[m->ver_len++] = c;
        } else {
            m->in_version = false;
            if (m->ver_len) {
                memcpy(m->version, m->ver, m->ver_len);
                m->version[m->ver_len] = 0;
            }
        }
    }
    if (m->in_error && m->err_len < sizeof m->error_text - 1) {
        char out = c >= 0x20 && c < 0x7f ? c : ' ';
        if (out != ' ' || (m->err_len && m->error_text[m->err_len - 1] != ' ')) {
            m->error_text[m->err_len++] = out;
            m->error_text[m->err_len] = 0;
        }
    }
    if (ends(m, BANNER)) {
        close_error(m, BANNER);
        m->banner = true;
        m->in_version = true;
        m->ver_len = 0;
    } else if (ends(m, "BL >")) {
        close_error(m, "BL >");
        m->prompt = true;
    } else if (ends(m, "upload complete")) {
        m->complete = true;
    } else if (ends(m, "upload aborted")) {
        m->aborted = true;
        m->in_error = true;
        m->err_len = 0;
        m->error_text[0] = 0;
    }
}

void gecko_menu_feed(gecko_menu_t *m, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        feed_byte(m, (char)data[i]);
    }
}

void gecko_menu_finish(gecko_menu_t *m)
{
    close_error(m, "");
}
