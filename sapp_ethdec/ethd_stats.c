/* The per-link statistics object: protocol mix, rates, talkers, VLANs, neighbors, DHCP servers,
 * STP, IPv6 routers, duplicate IPs and the event ring. */
#include <stdio.h>
#include <stdlib.h>

#include "ethd_priv.h"

#define TK_MAX      256     /* talkers */
#define TK_HASH     512     /* hash buckets, a power of two */
#define VL_MAX      64
#define NB_MAX      8
#define SRV_MAX     8
#define RT_MAX      4
#define EV_MAX      64
#define IP_MAX      128     /* IPv4 addresses watched for duplicates */
#define ROOT_MAX    16      /* root bridges remembered, one per PVST+ VLAN */

#define US_PER_S        1000000
#define DUP_WINDOW_US   (60 * (int64_t)US_PER_S)
#define TC_LIMIT_US     (10 * (int64_t)US_PER_S)
#define STORM_LIMIT_US  (10 * (int64_t)US_PER_S)
#define STORM_FPS       1000

typedef struct {
    ethd_talker_t t;
    uint16_t hnext;             /* next slot in the hash chain, 1-based, 0 = end */
    uint16_t lprev, lnext;      /* LRU list, most recently seen first, 1-based, 0 = none */
} tk_slot_t;

typedef struct {
    ethd_dir_stats_t d;
    bool sec_valid;
    int64_t sec;                /* the second being counted: t_us / 1e6 */
    uint64_t c_frames, c_bytes, c_bcast;
} dir_t;

typedef struct {
    uint8_t ip[4];
    uint8_t mac[6];
    int64_t last_us;
    bool ev_valid;
    int64_t ev_us;
} ipent_t;

typedef struct {
    uint16_t vlan;
    uint8_t root[8];
} root_t;

struct ethd_stats {
    dir_t dir[2];

    tk_slot_t tk[TK_MAX];
    uint16_t tk_hash[TK_HASH];
    uint16_t tk_head, tk_tail, tk_n;

    ethd_vlan_t vl[VL_MAX];
    int vl_n, vl_last;

    ethd_neighbor_t nb[NB_MAX];     /* oldest first */
    int nb_n;

    ethd_dhcp_server_t srv[SRV_MAX];    /* oldest first */
    int srv_n;
    uint32_t srv_total;
    ethd_dhcp_counts_t dhcp_counts;

    ethd_stp_state_t stp;
    root_t roots[ROOT_MAX];
    int roots_n, roots_next;
    bool tc_ev_valid;
    int64_t tc_ev_us;

    ethd_router_t rt[RT_MAX];       /* oldest first */
    int rt_n;

    ipent_t ips[IP_MAX];
    int ips_n;

    ethd_event_t ev[EV_MAX];
    uint32_t ev_seq;                /* sequence number of the newest event, 0 = none */

    bool storm_valid;
    int64_t storm_us;
};

ethd_stats_t *ethd_stats_create(void)
{
    return calloc(1, sizeof(ethd_stats_t));
}

void ethd_stats_destroy(ethd_stats_t *s)
{
    free(s);
}

void ethd_stats_reset(ethd_stats_t *s)
{
    if (s) {
        memset(s, 0, sizeof *s);
    }
}

/* ------------------------------------------------------------------ events */

static void ev_addf(ethd_stats_t *s, ethd_ev_type_t type, int dir, int64_t t_us, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static void ev_addf(ethd_stats_t *s, ethd_ev_type_t type, int dir, int64_t t_us, const char *fmt, ...)
{
    ethd_event_t *e = &s->ev[s->ev_seq % EV_MAX];
    s->ev_seq++;
    e->seq = s->ev_seq;
    e->type = type;
    e->dir = dir;
    e->t_us = t_us;
    va_list ap;
    va_start(ap, fmt);
    if (vsnprintf(e->text, sizeof e->text, fmt, ap) < 0) {
        e->text[0] = '\0';
    }
    va_end(ap);
}

int ethd_stats_events(const ethd_stats_t *s, uint32_t after, ethd_event_t *out, int max, uint32_t *last)
{
    int n = 0;
    if (s && out && max > 0 && after < s->ev_seq) {
        uint32_t first = s->ev_seq > EV_MAX ? s->ev_seq - EV_MAX + 1 : 1;
        uint32_t from = after + 1 > first ? after + 1 : first;
        for (uint32_t q = from; q <= s->ev_seq && n < max; q++) {
            out[n++] = s->ev[(q - 1) % EV_MAX];
        }
    }
    if (last) {
        *last = n > 0 ? out[n - 1].seq : after;
    }
    return n;
}

/* ------------------------------------------------------------------ rates */

/* Closes the counted second when t_us is in a later one. */
static void dir_roll(ethd_stats_t *s, int dir, int64_t t_us)
{
    dir_t *d = &s->dir[dir];
    int64_t sec = t_us > 0 ? t_us / US_PER_S : 0;
    if (!d->sec_valid) {
        d->sec_valid = true;
        d->sec = sec;
        return;
    }
    if (sec <= d->sec) {
        return;     /* the same second, or a clock that stepped back a little */
    }
    d->d.fps = (double)d->c_frames;
    d->d.mbps = (double)d->c_bytes * 8.0 / 1e6;
    d->d.bcast_fps = (double)d->c_bcast;
    if (d->d.fps > d->d.peak_fps) {
        d->d.peak_fps = d->d.fps;
    }
    if (d->d.mbps > d->d.peak_mbps) {
        d->d.peak_mbps = d->d.mbps;
    }
    if (d->c_bcast > STORM_FPS && (!s->storm_valid || t_us - s->storm_us >= STORM_LIMIT_US)) {
        s->storm_valid = true;
        s->storm_us = t_us;
        ev_addf(s, ETHD_EV_BCAST_STORM, dir, t_us, "Broadcast storm: %lu frames/s on port %d",
                (unsigned long)d->c_bcast, dir);
    }
    if (sec - d->sec > 1) {     /* the second just before this one saw nothing */
        d->d.fps = 0;
        d->d.mbps = 0;
        d->d.bcast_fps = 0;
    }
    d->sec = sec;
    d->c_frames = d->c_bytes = d->c_bcast = 0;
}

void ethd_stats_tick(ethd_stats_t *s, int64_t t_us)
{
    if (s) {
        dir_roll(s, 0, t_us);
        dir_roll(s, 1, t_us);
    }
}

void ethd_stats_dir(const ethd_stats_t *s, int dir, ethd_dir_stats_t *out)
{
    if (!out) {
        return;
    }
    if (!s || dir < 0 || dir > 1) {
        memset(out, 0, sizeof *out);
        return;
    }
    *out = s->dir[dir].d;
}

/* ------------------------------------------------------------------ talkers */

static unsigned mac_hash(const uint8_t *m)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) {
        h = (h ^ m[i]) * 16777619u;
    }
    return (h ^ (h >> 9)) & (TK_HASH - 1);
}

#define TK(i) (&s->tk[(i) - 1])

static void lru_unlink(ethd_stats_t *s, uint16_t i)
{
    tk_slot_t *k = TK(i);
    if (k->lprev) {
        TK(k->lprev)->lnext = k->lnext;
    } else {
        s->tk_head = k->lnext;
    }
    if (k->lnext) {
        TK(k->lnext)->lprev = k->lprev;
    } else {
        s->tk_tail = k->lprev;
    }
    k->lprev = k->lnext = 0;
}

static void lru_push_front(ethd_stats_t *s, uint16_t i)
{
    tk_slot_t *k = TK(i);
    k->lprev = 0;
    k->lnext = s->tk_head;
    if (s->tk_head) {
        TK(s->tk_head)->lprev = i;
    } else {
        s->tk_tail = i;
    }
    s->tk_head = i;
}

static void hash_remove(ethd_stats_t *s, uint16_t i)
{
    uint16_t *pp = &s->tk_hash[mac_hash(TK(i)->t.mac)];
    while (*pp && *pp != i) {
        pp = &TK(*pp)->hnext;
    }
    if (*pp == i) {
        *pp = TK(i)->hnext;
    }
}

static ethd_talker_t *talker_get(ethd_stats_t *s, const uint8_t *mac)
{
    unsigned h = mac_hash(mac);
    for (uint16_t i = s->tk_hash[h]; i; i = TK(i)->hnext) {
        if (memcmp(TK(i)->t.mac, mac, 6) == 0) {
            if (s->tk_head != i) {
                lru_unlink(s, i);
                lru_push_front(s, i);
            }
            return &TK(i)->t;
        }
    }
    uint16_t i;
    if (s->tk_n < TK_MAX) {
        i = (uint16_t)(++s->tk_n);
    } else {
        i = s->tk_tail;     /* the least recently seen */
        hash_remove(s, i);
        lru_unlink(s, i);
    }
    memset(TK(i), 0, sizeof *TK(i));
    memcpy(TK(i)->t.mac, mac, 6);
    TK(i)->hnext = s->tk_hash[h];
    s->tk_hash[h] = i;
    lru_push_front(s, i);
    return &TK(i)->t;
}

int ethd_stats_talkers(const ethd_stats_t *s, ethd_talker_t *out, int max)
{
    int n = 0;
    if (!s || !out || max <= 0) {
        return 0;
    }
    for (int k = 0; k < s->tk_n; k++) {
        const ethd_talker_t *t = &s->tk[k].t;
        int pos = n;
        while (pos > 0 && (out[pos - 1].bytes < t->bytes ||
                           (out[pos - 1].bytes == t->bytes && out[pos - 1].last_us < t->last_us))) {
            pos--;
        }
        if (pos >= max) {
            continue;
        }
        int end = n < max ? n : max - 1;
        for (int j = end; j > pos; j--) {
            out[j] = out[j - 1];
        }
        out[pos] = *t;
        if (n < max) {
            n++;
        }
    }
    return n;
}

/* ------------------------------------------------------------------ VLANs */

static void vlan_seen(ethd_stats_t *s, int dir, uint16_t vid, int64_t t_us)
{
    int idx = -1;
    if (s->vl_last < s->vl_n && s->vl[s->vl_last].vid == vid) {
        idx = s->vl_last;
    } else {
        for (int i = 0; i < s->vl_n; i++) {
            if (s->vl[i].vid == vid) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0) {
        if (s->vl_n < VL_MAX) {
            idx = s->vl_n++;
        } else {
            idx = 0;
            for (int i = 1; i < s->vl_n; i++) {
                if (s->vl[i].last_us < s->vl[idx].last_us) {
                    idx = i;
                }
            }
        }
        memset(&s->vl[idx], 0, sizeof s->vl[idx]);
        s->vl[idx].vid = vid;
        ev_addf(s, ETHD_EV_VLAN, dir, t_us, "New VLAN %u", (unsigned)vid);
    }
    s->vl_last = idx;
    s->vl[idx].frames++;
    s->vl[idx].last_us = t_us;
}

int ethd_stats_vlans(const ethd_stats_t *s, ethd_vlan_t *out, int max)
{
    int n = 0;
    if (!s || !out || max <= 0) {
        return 0;
    }
    for (int k = 0; k < s->vl_n; k++) {
        const ethd_vlan_t *v = &s->vl[k];
        int pos = n;
        while (pos > 0 && out[pos - 1].frames < v->frames) {
            pos--;
        }
        if (pos >= max) {
            continue;
        }
        int end = n < max ? n : max - 1;
        for (int j = end; j > pos; j--) {
            out[j] = out[j - 1];
        }
        out[pos] = *v;
        if (n < max) {
            n++;
        }
    }
    return n;
}

/* ------------------------------------------------------------------ neighbors */

/* Finds the neighbor with this kind and key, or adds it (replacing the least recently seen one
 * when the table is full). *is_new says which. */
static ethd_neighbor_t *nb_get(ethd_stats_t *s, ethd_nb_kind_t kind, const char *k1, const char *k2,
                               bool *is_new)
{
    for (int i = 0; i < s->nb_n; i++) {
        ethd_neighbor_t *n = &s->nb[i];
        if (n->kind != kind) {
            continue;
        }
        const char *a = kind == ETHD_NB_LLDP ? n->u.lldp.chassis_id : n->u.cdp.device_id;
        const char *b = kind == ETHD_NB_LLDP ? n->u.lldp.port_id : n->u.cdp.port_id;
        if (strcmp(a, k1) == 0 && strcmp(b, k2) == 0) {
            *is_new = false;
            return n;
        }
    }
    if (s->nb_n == NB_MAX) {
        int old = 0;
        for (int i = 1; i < s->nb_n; i++) {
            if (s->nb[i].last_us < s->nb[old].last_us) {
                old = i;
            }
        }
        memmove(&s->nb[old], &s->nb[old + 1], (size_t)(s->nb_n - old - 1) * sizeof s->nb[0]);
        s->nb_n--;
    }
    ethd_neighbor_t *n = &s->nb[s->nb_n++];
    memset(n, 0, sizeof *n);
    n->kind = kind;
    *is_new = true;
    return n;
}

static void nb_touch(ethd_neighbor_t *n, bool is_new, int dir, const uint8_t *src, int64_t t_us)
{
    if (is_new) {
        n->first_us = t_us;
    }
    n->dir = dir;
    memcpy(n->src, src, 6);
    n->count++;
    n->last_us = t_us;
}

static void on_lldp(ethd_stats_t *s, int dir, const ethd_frame_t *fr, int64_t t_us)
{
    ethd_lldp_t l;
    if (!ethd_parse_lldp(fr->payload, fr->payload_len, &l)) {
        return;
    }
    bool is_new;
    ethd_neighbor_t *n = nb_get(s, ETHD_NB_LLDP, l.chassis_id, l.port_id, &is_new);
    n->u.lldp = l;
    nb_touch(n, is_new, dir, fr->src, t_us);
    if (is_new) {
        ev_addf(s, ETHD_EV_NEIGHBOR, dir, t_us, "New LLDP neighbor %s port %s",
                l.sys_name[0] ? l.sys_name : l.chassis_id, l.port_id);
    }
}

static void on_cdp(ethd_stats_t *s, int dir, const ethd_frame_t *fr, int64_t t_us)
{
    ethd_cdp_t c;
    if (!ethd_parse_cdp(fr->payload, fr->payload_len, &c)) {
        return;
    }
    bool is_new;
    ethd_neighbor_t *n = nb_get(s, ETHD_NB_CDP, c.device_id, c.port_id, &is_new);
    n->u.cdp = c;
    nb_touch(n, is_new, dir, fr->src, t_us);
    if (is_new) {
        ev_addf(s, ETHD_EV_NEIGHBOR, dir, t_us, "New CDP neighbor %s port %s", c.device_id, c.port_id);
    }
}

int ethd_stats_neighbors(const ethd_stats_t *s, ethd_neighbor_t *out, int max)
{
    int n = 0;
    if (!s || !out) {
        return 0;
    }
    for (int i = s->nb_n - 1; i >= 0 && n < max; i--) {
        out[n++] = s->nb[i];
    }
    return n;
}

/* ------------------------------------------------------------------ ARP: duplicate addresses */

static void on_arp(ethd_stats_t *s, int dir, const ethd_frame_t *fr, int64_t t_us)
{
    ethd_arp_t a;
    if (!ethd_parse_arp(fr->payload, fr->payload_len, &a) || (a.spa[0] | a.spa[1] | a.spa[2] | a.spa[3]) == 0) {
        return;
    }
    ipent_t *e = NULL;
    for (int i = 0; i < s->ips_n; i++) {
        if (memcmp(s->ips[i].ip, a.spa, 4) == 0) {
            e = &s->ips[i];
            break;
        }
    }
    if (!e) {
        if (s->ips_n < IP_MAX) {
            e = &s->ips[s->ips_n++];
        } else {
            e = &s->ips[0];
            for (int i = 1; i < s->ips_n; i++) {
                if (s->ips[i].last_us < e->last_us) {
                    e = &s->ips[i];
                }
            }
        }
        memset(e, 0, sizeof *e);
        memcpy(e->ip, a.spa, 4);
        memcpy(e->mac, a.sha, 6);
        e->last_us = t_us;
        return;
    }
    if (memcmp(e->mac, a.sha, 6) != 0) {
        if (t_us - e->last_us <= DUP_WINDOW_US && (!e->ev_valid || t_us - e->ev_us >= DUP_WINDOW_US)) {
            char ip[16], m1[18], m2[18];
            ethd_ip4_str(a.spa, ip);
            ethd_mac_str(e->mac, m1);
            ethd_mac_str(a.sha, m2);
            e->ev_valid = true;
            e->ev_us = t_us;
            ev_addf(s, ETHD_EV_DUP_IP, dir, t_us, "Duplicate IP %s: %s and %s", ip, m1, m2);
        }
        memcpy(e->mac, a.sha, 6);
    }
    e->last_us = t_us;
}

/* ------------------------------------------------------------------ DHCP */

static void on_dhcp(ethd_stats_t *s, int dir, const ethd_frame_t *fr, const ethd_ip_t *ip, int64_t t_us)
{
    ethd_dhcp_t d;
    if (ip->ver != 4 || ip->fragment || !ip->l7 || !ethd_parse_dhcp(ip->l7, ip->l7_len, &d)) {
        return;
    }
    if (d.msg_type <= ETHD_DHCP_INFORM) {
        s->dhcp_counts.by_type[d.msg_type]++;
    }
    if (d.op != 2 || (d.msg_type != ETHD_DHCP_OFFER && d.msg_type != ETHD_DHCP_ACK &&
                      d.msg_type != ETHD_DHCP_NAK)) {
        return;
    }
    const uint8_t *sid = d.has_server_id ? d.server_id : ip->src;
    ethd_dhcp_server_t *v = NULL;
    for (int i = 0; i < s->srv_n; i++) {
        if (memcmp(s->srv[i].server_id, sid, 4) == 0) {
            v = &s->srv[i];
            break;
        }
    }
    if (!v) {
        if (s->srv_n == SRV_MAX) {
            int old = 0;
            for (int i = 1; i < s->srv_n; i++) {
                if (s->srv[i].last_us < s->srv[old].last_us) {
                    old = i;
                }
            }
            memmove(&s->srv[old], &s->srv[old + 1], (size_t)(s->srv_n - old - 1) * sizeof s->srv[0]);
            s->srv_n--;
        }
        v = &s->srv[s->srv_n++];
        memset(v, 0, sizeof *v);
        memcpy(v->server_id, sid, 4);
        v->first_us = t_us;
        s->srv_total++;
        char a[16], m[18];
        ethd_ip4_str(sid, a);
        ethd_mac_str(fr->src, m);
        if (s->srv_total == 1) {
            ev_addf(s, ETHD_EV_DHCP_SERVER, dir, t_us, "DHCP server %s (%s)", a, m);
        } else if (s->srv_total == 2) {
            ev_addf(s, ETHD_EV_ROGUE_DHCP, dir, t_us, "Second DHCP server %s (%s) answering", a, m);
        } else {
            ev_addf(s, ETHD_EV_ROGUE_DHCP, dir, t_us, "Another DHCP server %s (%s) answering", a, m);
        }
    }
    memcpy(v->mac, fr->src, 6);
    v->last_us = t_us;
    if (d.msg_type == ETHD_DHCP_OFFER) {
        v->offers++;
    } else if (d.msg_type == ETHD_DHCP_ACK) {
        v->acks++;
    } else {
        v->naks++;
    }
    if (d.msg_type != ETHD_DHCP_NAK) {
        memcpy(v->last_yiaddr, d.yiaddr, 4);
        if (d.has_router) {
            v->has_router = true;
            memcpy(v->router, d.router, 4);
        }
        if (d.has_subnet) {
            v->has_subnet = true;
            memcpy(v->subnet, d.subnet, 4);
        }
        if (d.n_dns) {
            v->n_dns = d.n_dns;
            memcpy(v->dns, d.dns, sizeof v->dns);
        }
        if (d.has_lease) {
            v->lease_s = d.lease_s;
        }
    }
}

int ethd_stats_dhcp_servers(const ethd_stats_t *s, ethd_dhcp_server_t *out, int max)
{
    int n = 0;
    if (!s || !out) {
        return 0;
    }
    for (int i = 0; i < s->srv_n && n < max; i++) {
        out[n++] = s->srv[i];
    }
    return n;
}

void ethd_stats_dhcp_counts(const ethd_stats_t *s, ethd_dhcp_counts_t *out)
{
    if (!out) {
        return;
    }
    if (s) {
        *out = s->dhcp_counts;
    } else {
        memset(out, 0, sizeof *out);
    }
}

/* ------------------------------------------------------------------ STP */

static void on_stp(ethd_stats_t *s, int dir, const ethd_frame_t *fr, int64_t t_us)
{
    ethd_stp_t b;
    if (!ethd_parse_stp(fr->payload, fr->payload_len, fr->snap, &b)) {
        return;
    }
    s->stp.seen = true;
    s->stp.last = b;
    s->stp.bpdus++;
    s->stp.last_us = t_us;
    if (b.tc) {
        s->stp.tc_count++;
        if (!s->tc_ev_valid || t_us - s->tc_ev_us >= TC_LIMIT_US) {
            s->tc_ev_valid = true;
            s->tc_ev_us = t_us;
            if (b.bpdu_type == 0x80) {
                ev_addf(s, ETHD_EV_STP_TC, dir, t_us, "STP topology change notification");
            } else {
                char br[40];
                ethd_bridge_id_str(b.bridge_id, br, sizeof br);
                ev_addf(s, ETHD_EV_STP_TC, dir, t_us, "STP topology change from bridge %s", br);
            }
        }
    }
    if (b.bpdu_type == 0x80) {
        return;     /* a TCN carries no root bridge */
    }
    root_t *r = NULL;
    for (int i = 0; i < s->roots_n; i++) {
        if (s->roots[i].vlan == b.pvst_vlan) {
            r = &s->roots[i];
            break;
        }
    }
    char nw[40], vl[16] = "";
    ethd_bridge_id_str(b.root_id, nw, sizeof nw);
    if (b.pvst_vlan) {
        snprintf(vl, sizeof vl, " (VLAN %u)", (unsigned)b.pvst_vlan);
    }
    if (!r) {
        if (s->roots_n < ROOT_MAX) {
            r = &s->roots[s->roots_n++];
        } else {
            r = &s->roots[s->roots_next];
            s->roots_next = (s->roots_next + 1) % ROOT_MAX;
        }
        r->vlan = b.pvst_vlan;
        memcpy(r->root, b.root_id, 8);
        ev_addf(s, ETHD_EV_STP_ROOT, dir, t_us, "STP root bridge %s%s", nw, vl);
    } else if (memcmp(r->root, b.root_id, 8) != 0) {
        char old[40];
        ethd_bridge_id_str(r->root, old, sizeof old);
        memcpy(r->root, b.root_id, 8);
        ev_addf(s, ETHD_EV_STP_ROOT, dir, t_us, "STP root bridge changed to %s%s (was %s)", nw, vl, old);
    }
}

void ethd_stats_stp(const ethd_stats_t *s, ethd_stp_state_t *out)
{
    if (!out) {
        return;
    }
    if (s) {
        *out = s->stp;
    } else {
        memset(out, 0, sizeof *out);
    }
}

/* ------------------------------------------------------------------ router advertisements */

static void on_ra(ethd_stats_t *s, int dir, const ethd_frame_t *fr, const ethd_ip_t *ip, int64_t t_us)
{
    ethd_ra_t ra;
    if (ip->ver != 6 || ip->icmp_type != 134 || !ethd_parse_ra(ip->l4, ip->l4_len, &ra)) {
        return;
    }
    ethd_router_t *r = NULL;
    for (int i = 0; i < s->rt_n; i++) {
        if (memcmp(s->rt[i].ip6, ip->src, 16) == 0) {
            r = &s->rt[i];
            break;
        }
    }
    if (!r) {
        if (s->rt_n == RT_MAX) {
            int old = 0;
            for (int i = 1; i < s->rt_n; i++) {
                if (s->rt[i].last_us < s->rt[old].last_us) {
                    old = i;
                }
            }
            memmove(&s->rt[old], &s->rt[old + 1], (size_t)(s->rt_n - old - 1) * sizeof s->rt[0]);
            s->rt_n--;
        }
        r = &s->rt[s->rt_n++];
        memset(r, 0, sizeof *r);
        memcpy(r->ip6, ip->src, 16);
        char a[40], m[18];
        ethd_ip6_str(ip->src, a);
        ethd_mac_str(fr->src, m);
        ev_addf(s, ETHD_EV_RA_ROUTER, dir, t_us, "New IPv6 router %s (%s)", a, m);
    }
    memcpy(r->mac, fr->src, 6);
    r->ra = ra;
    r->count++;
    r->last_us = t_us;
}

int ethd_stats_routers(const ethd_stats_t *s, ethd_router_t *out, int max)
{
    int n = 0;
    if (!s || !out) {
        return 0;
    }
    for (int i = 0; i < s->rt_n && n < max; i++) {
        out[n++] = s->rt[i];
    }
    return n;
}

/* ------------------------------------------------------------------ feed */

void ethd_stats_feed(ethd_stats_t *s, int dir, const uint8_t *frame, size_t len, int64_t t_us)
{
    if (!s || dir < 0 || dir > 1) {
        return;
    }
    dir_roll(s, dir, t_us);
    dir_t *dd = &s->dir[dir];
    ethd_dir_stats_t *d = &dd->d;
    d->frames++;
    d->bytes += len;
    dd->c_frames++;
    dd->c_bytes += len;
    if (!frame || len < 14) {
        d->runts++;
        d->proto[ETHD_P_OTHER]++;
        return;
    }
    bool bc = ethd_is_broadcast(frame);
    if (bc) {
        d->bcast++;
        dd->c_bcast++;
    }
    if (ethd_is_multicast(frame)) {
        d->mcast++;
    }
    ethd_talker_t *tk = talker_get(s, frame + 6);
    tk->frames++;
    tk->bytes += len;
    tk->last_us = t_us;

    ethd_frame_t fr;
    if (!ethd_parse_frame(frame, len, &fr)) {
        d->proto[ETHD_P_OTHER]++;
        return;
    }
    tk->vlan = fr.n_vlans ? fr.vlan_id[0] : 0;
    if (fr.n_vlans) {
        d->tagged++;
        if (fr.vlan_id[0] != 0) {   /* VID 0 is a priority tag, not a VLAN */
            vlan_seen(s, dir, fr.vlan_id[0], t_us);
        }
    }
    ethd_ip_t ip;
    ethd_proto_t p = ethd_classify(&fr, &ip);
    d->proto[p]++;
    if (ip.ver == 4 && (ip.src[0] | ip.src[1] | ip.src[2] | ip.src[3]) != 0) {
        tk->has_ip4 = true;
        memcpy(tk->ip4, ip.src, 4);
    }
    switch (p) {
    case ETHD_P_ARP:
        on_arp(s, dir, &fr, t_us);
        break;
    case ETHD_P_LLDP:
        on_lldp(s, dir, &fr, t_us);
        break;
    case ETHD_P_CDP:
        on_cdp(s, dir, &fr, t_us);
        break;
    case ETHD_P_STP:
        on_stp(s, dir, &fr, t_us);
        break;
    case ETHD_P_DHCP:
        on_dhcp(s, dir, &fr, &ip, t_us);
        break;
    case ETHD_P_NDP:
        on_ra(s, dir, &fr, &ip, t_us);
        break;
    default:
        break;
    }
}
