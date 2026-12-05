/* ARP (RFC 826), DHCPv4 (RFC 2131/2132) and IPv6 router advertisements (RFC 4861, RFC 8106). */
#include "ethd_priv.h"

/* ------------------------------------------------------------------ ARP */

bool ethd_parse_arp(const uint8_t *p, size_t len, ethd_arp_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!p || len < 28) {
        return false;
    }
    /* Ethernet (1), IPv4 (0x0800), hardware length 6, protocol length 4. */
    if (ethd_rd16(p) != 1 || ethd_rd16(p + 2) != 0x0800 || p[4] != 6 || p[5] != 4) {
        return false;
    }
    out->op = ethd_rd16(p + 6);
    if (out->op != 1 && out->op != 2) {
        return false;
    }
    memcpy(out->sha, p + 8, 6);
    memcpy(out->spa, p + 14, 4);
    memcpy(out->tha, p + 18, 6);
    memcpy(out->tpa, p + 24, 4);
    out->gratuitous = memcmp(out->spa, out->tpa, 4) == 0;
    out->probe = out->op == 1 && out->spa[0] == 0 && out->spa[1] == 0 && out->spa[2] == 0 &&
                 out->spa[3] == 0;
    return true;
}

/* ------------------------------------------------------------------ DHCP */

const char *ethd_dhcp_type_name(uint8_t t)
{
    static const char *const names[] = {"BOOTP", "Discover", "Offer", "Request", "Decline",
                                        "Ack", "Nak", "Release", "Inform"};
    return t < sizeof names / sizeof names[0] ? names[t] : "?";
}

bool ethd_parse_dhcp(const uint8_t *p, size_t len, ethd_dhcp_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!p || len < 240) {
        return false;
    }
    if (p[0] != 1 && p[0] != 2) {
        return false;
    }
    if (p[236] != 99 || p[237] != 130 || p[238] != 83 || p[239] != 99) {
        return false;
    }
    out->op = p[0];
    out->xid = ethd_rd32(p + 4);
    memcpy(out->ciaddr, p + 12, 4);
    memcpy(out->yiaddr, p + 16, 4);
    memcpy(out->siaddr, p + 20, 4);
    memcpy(out->giaddr, p + 24, 4);
    memcpy(out->chaddr, p + 28, 6);

    size_t off = 240;
    while (off < len) {
        uint8_t code = p[off++];
        if (code == 0) {
            continue;
        }
        if (code == 255) {
            break;
        }
        if (off >= len) {
            return false;
        }
        size_t l = p[off++];
        if (off + l > len) {
            return false;
        }
        const uint8_t *v = p + off;
        off += l;
        switch (code) {
        case 53:
            if (l >= 1) {
                out->msg_type = v[0];
            }
            break;
        case 54:
            if (l >= 4) {
                out->has_server_id = true;
                memcpy(out->server_id, v, 4);
            }
            break;
        case 50:
            if (l >= 4) {
                out->has_requested = true;
                memcpy(out->requested_ip, v, 4);
            }
            break;
        case 1:
            if (l >= 4) {
                out->has_subnet = true;
                memcpy(out->subnet, v, 4);
            }
            break;
        case 3:
            if (l >= 4) {
                out->has_router = true;
                memcpy(out->router, v, 4);
            }
            break;
        case 6: {
            size_t n = l / 4;
            out->n_dns = (uint8_t)(n < 2 ? n : 2);
            for (unsigned i = 0; i < out->n_dns; i++) {
                memcpy(out->dns[i], v + 4 * i, 4);
            }
            break;
        }
        case 51:
            if (l >= 4) {
                out->has_lease = true;
                out->lease_s = ethd_rd32(v);
            }
            break;
        case 12:
            ethd_copy_str(out->hostname, sizeof out->hostname, v, l);
            break;
        case 15:
            ethd_copy_str(out->domain, sizeof out->domain, v, l);
            break;
        case 60:
            ethd_copy_str(out->vendor_class, sizeof out->vendor_class, v, l);
            break;
        case 82:
            out->has_relay_info = true;
            break;
        default:
            break;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ router advertisements */

bool ethd_parse_ra(const uint8_t *p, size_t len, ethd_ra_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!p || len < 16 || p[0] != 134) {
        return false;
    }
    out->hop_limit = p[4];
    out->managed = (p[5] & 0x80u) != 0;
    out->other = (p[5] & 0x40u) != 0;
    out->router_lifetime_s = ethd_rd16(p + 6);
    size_t off = 16;
    while (off < len) {
        if (off + 2 > len) {
            return false;
        }
        uint8_t type = p[off];
        size_t l = (size_t)p[off + 1] * 8;
        if (l == 0 || off + l > len) {
            return false;
        }
        const uint8_t *o = p + off;
        switch (type) {
        case 1:     /* source link-layer address: 2 + 6 */
            if (l >= 8 && !out->has_src_mac) {
                out->has_src_mac = true;
                memcpy(out->src_mac, o + 2, 6);
            }
            break;
        case 3:     /* prefix information, 32 bytes */
            if (l >= 32 && !out->has_prefix) {
                out->has_prefix = true;
                out->prefix_len = o[2];
                memcpy(out->prefix, o + 16, 16);
            }
            break;
        case 5:     /* MTU: 2 reserved, 4 MTU */
            if (l >= 8 && !out->has_mtu) {
                out->has_mtu = true;
                out->mtu = ethd_rd32(o + 4);
            }
            break;
        case 25:    /* RDNSS: 2 reserved, 4 lifetime, then addresses */
            if (l >= 24 && !out->has_rdnss) {
                out->has_rdnss = true;
                memcpy(out->rdnss, o + 8, 16);
            }
            break;
        default:
            break;
        }
        off += l;
    }
    return true;
}
