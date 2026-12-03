/* App handoff messages: encode and read (format in sn_handoff.h). */
#include <string.h>
#include "sn_handoff.h"

static bool set(const char *s)
{
    return s && s[0];
}

int sn_handoff_request(const char *to, const char *arg, uint8_t *out, size_t cap)
{
    if (!set(to)) {
        return -1;
    }
    sn_shared_kv_t kv[2] = {{"to", to}, {"arg", arg}};
    return sn_shared_encode(kv, set(arg) ? 2 : 1, out, cap);
}

int sn_handoff_delivery(const char *for_project, const char *from, const char *arg, uint8_t *out, size_t cap)
{
    if (!set(for_project)) {
        return -1;
    }
    sn_shared_kv_t kv[3] = {{"for", for_project}};
    int n = 1;
    if (set(from)) {
        kv[n++] = (sn_shared_kv_t){"from", from};
    }
    if (set(arg)) {
        kv[n++] = (sn_shared_kv_t){"arg", arg};
    }
    return sn_shared_encode(kv, n, out, cap);
}

sn_handoff_kind_t sn_handoff_parse(const uint8_t *blob, size_t len, sn_handoff_t *out)
{
    sn_handoff_t local;
    sn_handoff_t *h = out ? out : &local;
    memset(h, 0, sizeof(*h));
    if (!blob || !sn_shared_valid(blob, len)) {
        return SN_HANDOFF_NONE;
    }
    char to[SN_SHARED_VAL_MAX + 1], for_[SN_SHARED_VAL_MAX + 1];
    bool is_req = sn_shared_get(blob, len, "to", to, sizeof(to)) && to[0];
    bool is_del = sn_shared_get(blob, len, "for", for_, sizeof(for_)) && for_[0];
    if (is_req == is_del) {
        return SN_HANDOFF_NONE;
    }
    h->kind = is_req ? SN_HANDOFF_REQUEST : SN_HANDOFF_DELIVERY;
    strcpy(h->app, is_req ? to : for_);
    if (!sn_shared_get(blob, len, "arg", h->arg, sizeof(h->arg))) {
        h->arg[0] = 0;
    }
    if (!is_req && !sn_shared_get(blob, len, "from", h->from, sizeof(h->from))) {
        h->from[0] = 0;
    }
    return h->kind;
}

bool sn_handoff_blank(const uint8_t *hdr, size_t len)
{
    for (size_t i = 0; hdr && i < len; i++) {
        if (hdr[i] != 0xFF) {
            return false;
        }
    }
    return hdr != NULL;
}
