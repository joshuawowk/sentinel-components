/* Layer 2 neighbor and bridge protocols: LLDP (802.1AB), CDP, STP/RSTP/PVST+. */
#include "ethd_priv.h"

/* ------------------------------------------------------------------ LLDP */

static void mac_text(const uint8_t *m, char *out, size_t n)
{
    char t[18];
    ethd_mac_str(m, t);
    ethd_copy_str(out, n, (const uint8_t *)t, 17);
}

/* A network address: first byte is the IANA address family. */
static bool addr_text(uint8_t family, const uint8_t *a, size_t alen, char *out, size_t n)
{
    if (family == 1 && alen == 4) {
        char t[16];
        ethd_ip4_str(a, t);
        ethd_copy_str(out, n, (const uint8_t *)t, strlen(t));
        return true;
    }
    if (family == 2 && alen == 16) {
        char t[40];
        ethd_ip6_str(a, t);
        ethd_copy_str(out, n, (const uint8_t *)t, strlen(t));
        return true;
    }
    if (family == 6 && alen == 6) {
        mac_text(a, out, n);
        return true;
    }
    return false;
}

/* Chassis ID (is_port false) or port ID (true) value: subtype, then the id bytes. */
static void lldp_id(const uint8_t *v, size_t l, bool is_port, uint8_t *subtype, char *out, size_t n)
{
    *subtype = v[0];
    const uint8_t *id = v + 1;
    size_t il = l - 1;
    uint8_t mac_sub = is_port ? 3 : 4;
    uint8_t net_sub = is_port ? 4 : 5;
    if (v[0] == mac_sub && il == 6) {
        mac_text(id, out, n);
    } else if (v[0] == net_sub && il >= 1 && addr_text(id[0], id + 1, il - 1, out, n)) {
        /* done */
    } else {
        ethd_copy_str(out, n, id, il);
    }
}

static void lldp_8021(const uint8_t *d, size_t dl, ethd_lldp_t *o)
{
    if (dl < 1) {
        return;
    }
    if (d[0] == 1 && dl >= 3) {
        o->has_pvid = true;
        o->pvid = ethd_rd16(d + 1);
    } else if (d[0] == 3 && dl >= 4 && o->n_vlans < ETHD_LLDP_MAX_VLANS) {
        size_t nl = d[3];
        if (4 + nl <= dl) {
            o->vlan_id[o->n_vlans] = ethd_rd16(d + 1);
            ethd_copy_str(o->vlan_name[o->n_vlans], sizeof o->vlan_name[0], d + 4, nl);
            o->n_vlans++;
        }
    }
}

static void lldp_8023(const uint8_t *d, size_t dl, ethd_lldp_t *o)
{
    if (dl < 1) {
        return;
    }
    const uint8_t *v = d + 1;
    size_t vl = dl - 1;
    if (d[0] == 1 && vl >= 5) {
        o->has_macphy = true;
        o->autoneg_supported = (v[0] & 1u) != 0;
        o->autoneg_enabled = (v[0] & 2u) != 0;
        o->mau_type = ethd_rd16(v + 3);
    } else if (d[0] == 2 && vl >= 3) {
        /* MDI support, PSE pair, class; the 802.3at fields (type/source/priority, requested,
         * allocated) follow. Longer TLVs (802.3bt, type 3 and 4) keep these at the same offsets. */
        o->has_power = true;
        o->power_pse = (v[0] & 1u) != 0;
        o->power_class = v[2];
        if (vl >= 6) {
            o->power_requested_dw = ethd_rd16(v + 4);
        }
        if (vl >= 8) {
            o->power_allocated_dw = ethd_rd16(v + 6);
        }
    } else if (d[0] == 4 && vl >= 2) {
        o->has_max_frame = true;
        o->max_frame = ethd_rd16(v);
    }
}

static void lldp_med(const uint8_t *d, size_t dl, ethd_lldp_t *o)
{
    if (dl < 1) {
        return;
    }
    const uint8_t *v = d + 1;
    size_t vl = dl - 1;
    if (d[0] == 2 && vl >= 4 && !o->has_med_policy) {
        uint32_t x = ((uint32_t)v[1] << 16) | ((uint32_t)v[2] << 8) | v[3];
        o->has_med_policy = true;
        o->med_app_type = v[0];
        o->med_tagged = ((x >> 22) & 1u) != 0;
        o->med_vlan = (uint16_t)((x >> 9) & 0x0fffu);
        o->med_pcp = (uint8_t)((x >> 6) & 7u);
        o->med_dscp = (uint8_t)(x & 0x3fu);
    } else if (d[0] == 4 && vl >= 3) {
        o->has_med_power = true;
        o->med_power_prio = v[0] & 0x0fu;
        o->med_power_dw = ethd_rd16(v + 1);
    }
}

bool ethd_parse_lldp(const uint8_t *p, size_t len, ethd_lldp_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!p) {
        return false;
    }
    bool got_chassis = false, got_port = false, got_ttl = false, ended = false;
    size_t off = 0;
    while (off + 2 <= len) {
        uint16_t h = ethd_rd16(p + off);
        unsigned type = h >> 9;
        size_t l = h & 0x1ffu;
        off += 2;
        if (off + l > len) {
            return false;
        }
        const uint8_t *v = p + off;
        off += l;
        if (type == 0) {
            ended = true;
            break;
        }
        switch (type) {
        case 1:
            if (l < 2) {
                return false;
            }
            lldp_id(v, l, false, &out->chassis_subtype, out->chassis_id, sizeof out->chassis_id);
            got_chassis = true;
            break;
        case 2:
            if (l < 2) {
                return false;
            }
            lldp_id(v, l, true, &out->port_subtype, out->port_id, sizeof out->port_id);
            got_port = true;
            break;
        case 3:
            if (l < 2) {
                return false;
            }
            out->ttl = ethd_rd16(v);
            got_ttl = true;
            break;
        case 4:
            ethd_copy_str(out->port_desc, sizeof out->port_desc, v, l);
            break;
        case 5:
            ethd_copy_str(out->sys_name, sizeof out->sys_name, v, l);
            break;
        case 6:
            ethd_copy_str(out->sys_desc, sizeof out->sys_desc, v, l);
            break;
        case 7:
            if (l >= 4) {
                out->has_caps = true;
                out->caps = ethd_rd16(v);
                out->caps_enabled = ethd_rd16(v + 2);
            }
            break;
        case 8:
            if (l >= 2 && out->mgmt_addr[0] == '\0') {
                size_t al = v[0];   /* family byte + address */
                if (al >= 2 && 1 + al <= l) {
                    addr_text(v[1], v + 2, al - 1, out->mgmt_addr, sizeof out->mgmt_addr);
                }
            }
            break;
        case 127:
            if (l >= 4) {
                uint32_t oui = ((uint32_t)v[0] << 16) | ((uint32_t)v[1] << 8) | v[2];
                const uint8_t *d = v + 3;
                size_t dl = l - 3;
                if (oui == 0x0080c2) {
                    lldp_8021(d, dl, out);
                } else if (oui == 0x00120f) {
                    lldp_8023(d, dl, out);
                } else if (oui == 0x0012bb) {
                    lldp_med(d, dl, out);
                }
            }
            break;
        default:
            break;
        }
    }
    if (!ended && off != len) {
        return false;   /* a TLV header cut short */
    }
    return got_chassis && got_port && got_ttl;
}

void ethd_lldp_caps_str(uint16_t caps, char *out, size_t n)
{
    static const char *const names[] = {"Other", "Repeater", "Bridge", "WLAN AP", "Router", "Telephone",
                                        "DOCSIS", "Station", "C-VLAN", "S-VLAN", "TPMR"};
    ethd_sb_t sb;
    ethd_sb_init(&sb, out, n);
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (caps & (1u << i)) {
            ethd_sb_item(&sb, names[i]);
        }
    }
}

/* ------------------------------------------------------------------ CDP */

/* Addresses TLV value: count(4), then per address: protocol type(1), protocol length(1),
 * protocol, address length(2), address. Writes the first IPv4 address. */
static void cdp_addr(const uint8_t *v, size_t l, char *out, size_t n)
{
    if (l < 4 || out[0] != '\0') {
        return;
    }
    uint32_t cnt = ethd_rd32(v);
    size_t off = 4;
    for (uint32_t i = 0; i < cnt && off + 2 <= l; i++) {
        size_t pl = v[off + 1];
        if (off + 2 + pl + 2 > l) {
            return;
        }
        const uint8_t *proto = v + off + 2;
        size_t al = ethd_rd16(v + off + 2 + pl);
        size_t ao = off + 2 + pl + 2;
        if (ao + al > l) {
            return;
        }
        if (v[off] == 1 && pl == 1 && proto[0] == 0xcc && al == 4) {   /* NLPID 0xCC = IP */
            char t[16];
            ethd_ip4_str(v + ao, t);
            ethd_copy_str(out, n, (const uint8_t *)t, strlen(t));
            return;
        }
        off = ao + al;
    }
}

bool ethd_parse_cdp(const uint8_t *p, size_t len, ethd_cdp_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!p || len < 4 || (p[0] != 1 && p[0] != 2)) {
        return false;
    }
    out->version = p[0];
    out->ttl = p[1];
    bool got_dev = false;
    size_t off = 4;
    while (off + 4 <= len) {
        unsigned type = ethd_rd16(p + off);
        size_t l = ethd_rd16(p + off + 2);
        if (l < 4 || off + l > len) {
            return false;
        }
        const uint8_t *v = p + off + 4;
        size_t vl = l - 4;
        off += l;
        switch (type) {
        case 0x0001:
            ethd_copy_str(out->device_id, sizeof out->device_id, v, vl);
            got_dev = true;
            break;
        case 0x0002:
            cdp_addr(v, vl, out->addr, sizeof out->addr);
            break;
        case 0x0003:
            ethd_copy_str(out->port_id, sizeof out->port_id, v, vl);
            break;
        case 0x0004:
            if (vl >= 4) {
                out->caps = ethd_rd32(v);
            }
            break;
        case 0x0005: {
            size_t k = 0;
            while (k < vl && v[k] != '\n' && v[k] != '\r') {
                k++;
            }
            ethd_copy_str(out->software, sizeof out->software, v, k);
            break;
        }
        case 0x0006:
            ethd_copy_str(out->platform, sizeof out->platform, v, vl);
            break;
        case 0x0009:
            ethd_copy_str(out->vtp_domain, sizeof out->vtp_domain, v, vl);
            break;
        case 0x000a:
            if (vl >= 2) {
                out->has_native_vlan = true;
                out->native_vlan = ethd_rd16(v);
            }
            break;
        case 0x000b:
            if (vl >= 1) {
                out->has_duplex = true;
                out->full_duplex = v[0] == 1;
            }
            break;
        case 0x000e:    /* appliance VLAN-ID: appliance ID(1), VLAN(2) */
            if (vl >= 3) {
                out->has_voice_vlan = true;
                out->voice_vlan = ethd_rd16(v + 1);
            }
            break;
        case 0x0010:
            if (vl >= 2) {
                out->has_power = true;
                out->power_mw = ethd_rd16(v);
            }
            break;
        case 0x0014:
            ethd_copy_str(out->sys_name, sizeof out->sys_name, v, vl);
            break;
        case 0x0016:
            cdp_addr(v, vl, out->mgmt_addr, sizeof out->mgmt_addr);
            break;
        default:
            break;
        }
    }
    if (off != len) {
        return false;   /* a TLV header cut short */
    }
    return got_dev;
}

void ethd_cdp_caps_str(uint32_t caps, char *out, size_t n)
{
    static const char *const names[] = {"Router", "TB Bridge", "SR Bridge", "Switch",
                                        "Host", "IGMP", "Repeater", "Phone"};
    ethd_sb_t sb;
    ethd_sb_init(&sb, out, n);
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (caps & (1u << i)) {
            ethd_sb_item(&sb, names[i]);
        }
    }
}

/* ------------------------------------------------------------------ STP */

bool ethd_parse_stp(const uint8_t *p, size_t len, bool pvst, ethd_stp_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!p || len < 4 || ethd_rd16(p) != 0) {
        return false;
    }
    out->version = p[2];
    out->bpdu_type = p[3];
    out->pvst = pvst;
    size_t base;
    if (p[3] == 0x80) {
        out->tc = true;
        return true;
    } else if (p[3] == 0x00) {
        base = 35;
    } else if (p[3] == 0x02) {
        base = 36;
    } else {
        return false;
    }
    if (len < base) {
        return false;
    }
    out->flags = p[4];
    out->tc = (p[4] & 1u) != 0;
    memcpy(out->root_id, p + 5, 8);
    out->root_cost = ethd_rd32(p + 13);
    memcpy(out->bridge_id, p + 17, 8);
    out->port_id = ethd_rd16(p + 25);
    out->msg_age = ethd_rd16(p + 27);
    out->max_age = ethd_rd16(p + 29);
    out->hello = ethd_rd16(p + 31);
    out->fwd_delay = ethd_rd16(p + 33);
    /* PVST+ appends an originating VLAN TLV: type 0, length 2, VLAN. */
    if (pvst && len >= base + 6 && ethd_rd16(p + base) == 0 && ethd_rd16(p + base + 2) == 2) {
        out->pvst_vlan = ethd_rd16(p + base + 4);
    }
    return true;
}

void ethd_bridge_id_str(const uint8_t id[8], char *out, size_t n)
{
    char m[18];
    ethd_mac_str(id + 2, m);
    ethd_sb_t sb;
    ethd_sb_init(&sb, out, n);
    ethd_sb_printf(&sb, "%u/%s", (unsigned)ethd_rd16(id), m);
}
