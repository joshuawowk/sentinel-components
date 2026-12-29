/* .gbl parser (include/gecko_gbl.h). Tag ids and layouts: UG489 chapter 2; see CLEAN-ROOM.md. */
#include <string.h>
#include "gecko_gbl.h"

#define TAG_HEADER      0x03A617EBu
#define TAG_VERSION_DEP 0x76A617EBu
#define TAG_APP_INFO    0xF40A0AF4u
#define TAG_SE_UPGRADE  0x5EA617EBu
#define TAG_BOOTLOADER  0xF50909F5u
#define TAG_PROG        0xFE0101FEu
#define TAG_PROG_2      0xFD0303FDu
#define TAG_PROG_LZ4    0xFD0505FDu
#define TAG_PROG_LZMA   0xFD0707FDu
#define TAG_DELTA       0xF80A0AF8u
#define TAG_DELTA_LZ4   0xF80B0BF8u
#define TAG_DELTA_LZMA  0xF80C0CF8u
#define TAG_METADATA    0xF60808F6u
#define TAG_CERTIFICATE 0xF30B0BF3u
#define TAG_SIGNATURE   0xF70A0AF7u
#define TAG_END         0xFC0404FCu
#define TAG_ENC_INIT    0xFA0606FAu
#define TAG_ENC_DATA    0xF90707F9u

enum { PH_HEADER, PH_BODY, PH_CRC, PH_DONE };

uint32_t gecko_crc32(uint32_t crc, const uint8_t *data, size_t len)
{
    static const uint32_t t[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        crc = (crc >> 4) ^ t[crc & 15];
        crc = (crc >> 4) ^ t[crc & 15];
    }
    return ~crc;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ---- the publisher's metadata: one flat JSON object ---- */

typedef struct { const char *p, *end; } js_t;

static void js_space(js_t *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n')) {
        j->p++;
    }
}

static bool js_eat(js_t *j, char c)
{
    js_space(j);
    if (j->p < j->end && *j->p == c) {
        j->p++;
        return true;
    }
    return false;
}

/* A string into out (cut to cap - 1; what is not printable ASCII becomes '?'). */
static bool js_string(js_t *j, char *out, size_t cap)
{
    size_t n = 0;
    if (!js_eat(j, '"')) {
        return false;
    }
    while (j->p < j->end) {
        char c = *j->p++;
        if (c == '"') {
            if (cap) {
                out[n] = 0;
            }
            return true;
        }
        if ((unsigned char)c < 0x20) {
            return false;
        }
        if (c == '\\') {
            if (j->p >= j->end) {
                return false;
            }
            c = *j->p++;
            if (c == 'u') {
                if (j->end - j->p < 4) {
                    return false;
                }
                j->p += 4;
                c = '?';
            } else if (c != '"' && c != '\\' && c != '/') {
                c = '?';
            }
        }
        if (n + 1 < cap) {
            out[n++] = (c >= 0x20 && c < 0x7f) ? c : '?';
        }
    }
    return false;
}

/* Any other value: a number, a word, or a nested object or array (by counting brackets). */
static bool js_skip(js_t *j)
{
    int depth = 0;
    const char *start;
    js_space(j);
    start = j->p;
    while (j->p < j->end) {
        char c = *j->p;
        if (c == '"') {
            if (!js_string(j, NULL, 0)) {
                return false;
            }
            continue;
        }
        if (c == '{' || c == '[') {
            depth++;
        } else if (c == '}' || c == ']') {
            if (depth == 0) {
                break;
            }
            depth--;
        } else if (c == ',' && depth == 0) {
            break;
        }
        j->p++;
    }
    return depth == 0 && j->p > start;
}

static bool ends_with(const char *s, const char *tail)
{
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && strcmp(s + a - b, tail) == 0;
}

static bool parse_meta(gecko_gbl_info_t *o, const char *p, size_t len)
{
    js_t j = {p, p + len};
    char key[40], val[64];
    while (j.end > j.p && j.end[-1] == 0) {
        j.end--;
    }
    if (!js_eat(&j, '{')) {
        return false;
    }
    if (!js_eat(&j, '}')) {
        do {
            if (!js_string(&j, key, sizeof key) || !js_eat(&j, ':')) {
                return false;
            }
            js_space(&j);
            if (j.p < j.end && *j.p == '"') {
                if (!js_string(&j, val, sizeof val)) {
                    return false;
                }
                if (!strcmp(key, "fw_type")) {
                    memcpy(o->fw_type, val, sizeof o->fw_type - 1);
                } else if (!strcmp(key, "sdk_version")) {
                    memcpy(o->sdk_version, val, sizeof o->sdk_version - 1);
                } else if ((ends_with(key, "_version") && strcmp(key, "metadata_version")) || !strcmp(key, "version")) {
                    if (!o->fw_version[0]) {
                        memcpy(o->fw_version, val, sizeof o->fw_version - 1);
                    }
                }
            } else {
                const char *v = j.p;
                if (!js_skip(&j)) {
                    return false;
                }
                if (!strcmp(key, "baudrate")) {
                    uint32_t n = 0;
                    while (v < j.p && *v >= '0' && *v <= '9' && n < 100000000) {
                        n = n * 10 + (uint32_t)(*v++ - '0');
                    }
                    o->baudrate = n;
                }
            }
        } while (js_eat(&j, ','));
        if (!js_eat(&j, '}')) {
            return false;
        }
    }
    js_space(&j);
    return j.p == j.end;
}

/* ---- tags ---- */

static void tag_done(gecko_gbl_t *g)
{
    gecko_gbl_info_t *o = &g->info;
    const uint8_t *d = g->cap;
    switch (g->tag) {
    case TAG_HEADER:
        if (g->len < 8) {
            g->err = GECKO_GBL_BAD_LENGTH;
            break;
        }
        o->gbl_version = le32(d);
        o->encrypted |= (le32(d + 4) & 0x00000001u) != 0;
        o->is_signed |= (le32(d + 4) & 0x00000100u) != 0;
        break;
    case TAG_APP_INFO:
        if (g->len >= 8) {
            o->has_app_info = true;
            o->app_type = le32(d);
            o->app_version = le32(d + 4);
        }
        break;
    case TAG_BOOTLOADER:
        o->has_bootloader = true;
        o->bootloader_version = g->len >= 4 ? le32(d) : 0;
        break;
    case TAG_SE_UPGRADE:
        o->has_secure_engine = true;
        break;
    case TAG_PROG:
    case TAG_PROG_2:
    case TAG_PROG_LZ4:
    case TAG_PROG_LZMA:
        if (g->len < 4) {
            g->err = GECKO_GBL_BAD_LENGTH;
            break;
        }
        o->has_application = true;
        /* Applications start at 0x00004000 or 0x08006000 (the two published layouts); below is
         * the bootloader, and any other region is not one we know. */
        if (le32(d) < 0x00004000u || (le32(d) >= 0x01000000u && le32(d) < 0x08006000u) || le32(d) >= 0x09000000u) {
            o->outside_application = true;
        }
        if (!o->has_address || le32(d) < o->flash_address) {
            o->flash_address = le32(d);
            o->has_address = true;
        }
        break;
    case TAG_DELTA:
    case TAG_DELTA_LZ4:
    case TAG_DELTA_LZMA:
        o->delta = true;
        break;
    case TAG_ENC_INIT:
    case TAG_ENC_DATA:
        o->encrypted = true;
        break;
    case TAG_SIGNATURE:
        o->is_signed = true;
        break;
    case TAG_VERSION_DEP:
    case TAG_CERTIFICATE:
        break;
    case TAG_METADATA:
        o->fw_type[0] = o->fw_version[0] = o->sdk_version[0] = 0;
        o->baudrate = 0;
        if (g->len <= GECKO_GBL_MAX_META && parse_meta(o, (const char *)d, g->len)) {
            o->meta = GECKO_META_OK;
        } else {
            o->meta = GECKO_META_BAD;
            o->fw_type[0] = o->fw_version[0] = o->sdk_version[0] = 0;
            o->baudrate = 0;
        }
        break;
    default:
        if (!o->unknown_tags++) {
            o->first_unknown_tag = g->tag;
        }
        break;
    }
}

void gecko_gbl_init(gecko_gbl_t *g)
{
    memset(g, 0, sizeof *g);
}

gecko_gbl_err_t gecko_gbl_feed(gecko_gbl_t *g, const uint8_t *data, size_t len)
{
    if (g->err) {
        return g->err;
    }
    if (len > GECKO_GBL_MAX_FILE - g->info.size) {
        return g->err = GECKO_GBL_TOO_BIG;
    }
    g->info.size += (uint32_t)len;
    while (len && !g->err) {
        size_t take = 1;
        if (g->phase == PH_HEADER) {
            g->crc = gecko_crc32(g->crc, data, 1);
            g->hdr[g->hdr_len++] = *data;
            if (g->hdr_len == 8) {
                bool first = g->tag == 0;
                g->hdr_len = 0;
                g->tag = le32(g->hdr);
                g->len = le32(g->hdr + 4);
                g->got = 0;
                if (first && g->tag != TAG_HEADER) {
                    g->err = GECKO_GBL_NOT_GBL;
                } else if (g->len > GECKO_GBL_MAX_FILE || (g->tag == TAG_END && g->len != 4)) {
                    g->err = GECKO_GBL_BAD_LENGTH;
                } else if (g->tag == TAG_END) {
                    g->phase = PH_CRC;
                } else if (g->len) {
                    g->phase = PH_BODY;
                } else {
                    tag_done(g);
                }
            }
        } else if (g->phase == PH_BODY) {
            take = g->len - g->got;
            if (take > len) {
                take = len;
            }
            if (g->got < sizeof g->cap) {
                size_t room = sizeof g->cap - g->got;
                memcpy(g->cap + g->got, data, take < room ? take : room);
            }
            g->crc = gecko_crc32(g->crc, data, take);
            g->got += (uint32_t)take;
            if (g->got == g->len) {
                g->phase = PH_HEADER;
                tag_done(g);
            }
        } else if (g->phase == PH_CRC) {
            g->hdr[g->hdr_len++] = *data;
            if (g->hdr_len == 4) {
                g->info.crc32 = le32(g->hdr);
                g->phase = PH_DONE;
                if (g->info.crc32 != g->crc) {
                    g->err = GECKO_GBL_BAD_CRC;
                }
            }
        } else if (*data != 0xFF && *data != 0x00) {    /* published files carry 0xFF padding */
            g->err = GECKO_GBL_TRAILING_DATA;
        }
        data += take;
        len -= take;
    }
    return g->err;
}

gecko_gbl_err_t gecko_gbl_finish(gecko_gbl_t *g)
{
    if (!g->err && g->phase != PH_DONE) {
        g->err = g->info.size < 8 ? GECKO_GBL_NOT_GBL : GECKO_GBL_TRUNCATED;
    }
    return g->err;
}

gecko_gbl_err_t gecko_gbl_check_file(gecko_gbl_t *g, const gecko_file_t *file, uint32_t *file_crc)
{
    uint8_t buf[256];
    uint32_t off = 0, crc = 0;
    gecko_gbl_init(g);
    if (file->size > GECKO_GBL_MAX_FILE) {
        return g->err = GECKO_GBL_TOO_BIG;
    }
    while (off < file->size) {
        size_t want = file->size - off < sizeof buf ? file->size - off : sizeof buf;
        int n = file->read_at(file->ctx, off, buf, want);
        if (n <= 0 || (size_t)n > want) {
            return g->err = GECKO_GBL_READ_ERROR;
        }
        crc = gecko_crc32(crc, buf, (size_t)n);
        if (gecko_gbl_feed(g, buf, (size_t)n)) {
            return g->err;
        }
        off += (uint32_t)n;
    }
    if (file_crc) {
        *file_crc = crc;
    }
    return gecko_gbl_finish(g);
}

gecko_refuse_t gecko_gbl_refusal(const gecko_gbl_info_t *o)
{
    return o->has_bootloader      ? GECKO_REFUSE_BOOTLOADER
           : o->has_secure_engine ? GECKO_REFUSE_SECURE_ENGINE
           : o->encrypted         ? GECKO_REFUSE_ENCRYPTED
           : o->delta             ? GECKO_REFUSE_DELTA
           : o->unknown_tags      ? GECKO_REFUSE_UNKNOWN_TAG
           : !o->has_application  ? GECKO_REFUSE_NO_APPLICATION
           : o->outside_application ? GECKO_REFUSE_ADDRESS
                                  : GECKO_REFUSE_NONE;
}

const char *gecko_gbl_err_text(gecko_gbl_err_t err)
{
    static const char *const t[] = {
        "The file is good.", "This is not a .gbl file.", "The file is cut off.",
        "The file is damaged: a part has an impossible length.", "The file is damaged: its checksum does not match.",
        "The file has unexpected data after its end.", "The file is too large to be an image for a stick.",
        "The file could not be read.",
    };
    return (unsigned)err < sizeof t / sizeof t[0] ? t[err] : "Unknown file error.";
}

const char *gecko_refuse_text(gecko_refuse_t why)
{
    static const char *const t[] = {
        "The file can be written.",
        "The file updates the bootloader. A mistake there can leave the stick unusable, so it is not written.",
        "The file updates the chip's Secure Engine. That cannot be undone, so it is not written.",
        "The file is encrypted, so what it would change cannot be checked. It is not written.",
        "The file is a patch for one particular installed version. Patches are not supported.",
        "The file holds no application.",
        "The file holds a part this version does not know, so what it would change cannot be checked. It is not written.",
        "The file writes outside the application's area, where the bootloader is. It is not written.",
    };
    return (unsigned)why < sizeof t / sizeof t[0] ? t[why] : "Unknown reason.";
}
