#include <rex/net.h>
#include <rex/hal.h>
#include <rex/serial.h>

/* ============================================================================
 * Bare-Metal Network Stack: Ethernet II, ARP, IPv4, ICMP, UDP, DHCP, TCP
 * Strict-alignment safe for both x86_64 and aarch64.
 * ============================================================================ */

#define ETH_TYPE_ARP  0x0806U
#define ETH_TYPE_IPV4 0x0800U

#define IP_PROTO_ICMP 1U
#define IP_PROTO_TCP  6U
#define IP_PROTO_UDP  17U

#define TCP_FIN 0x01U
#define TCP_SYN 0x02U
#define TCP_RST 0x04U
#define TCP_PSH 0x08U
#define TCP_ACK 0x10U

#define ARP_TABLE_SIZE 16U

typedef struct arp_entry {
    bool     valid;
    uint32_t ip;
    uint8_t  mac[6];
} arp_entry_t;

static struct {
    bool     present;
    bool     link_up;
    bool     dhcp_ok;
    uint8_t  mac[6];
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns;
    uint16_t ip_id;
    uint16_t icmp_seq;
    uint16_t tcp_ephem;
} g_net;

static arp_entry_t g_arp[ARP_TABLE_SIZE];
static uint8_t     g_rx_pkt[2048];
static uint8_t     g_tx_pkt[2048];

static const uint8_t g_bcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static inline uint16_t rd16_be(const uint8_t *p) {
    return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

static inline uint32_t rd32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static inline void wr16_be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFFU);
    p[1] = (uint8_t)(v & 0xFFU);
}

static inline void wr32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFU);
    p[1] = (uint8_t)((v >> 16) & 0xFFU);
    p[2] = (uint8_t)((v >> 8) & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

uint16_t net_checksum16(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t sum = 0;
    while (len >= 2) {
        sum += rd16_be(p);
        p   += 2;
        len -= 2;
    }
    if (len == 1) {
        sum += (uint32_t)p[0] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFU);
}

static uint16_t tcp_udp_checksum(uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
                                 const uint8_t *seg, size_t seg_len) {
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFFU;
    sum += src_ip & 0xFFFFU;
    sum += (dst_ip >> 16) & 0xFFFFU;
    sum += dst_ip & 0xFFFFU;
    sum += (uint32_t)proto;
    sum += (uint32_t)seg_len;

    const uint8_t *p = seg;
    size_t len = seg_len;
    while (len >= 2) {
        sum += rd16_be(p);
        p   += 2;
        len -= 2;
    }
    if (len == 1) {
        sum += (uint32_t)p[0] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFU);
}

bool net_parse_ip(const char *str, uint32_t *out_ip) {
    if (!str || !out_ip) return false;
    uint32_t parts[4] = { 0, 0, 0, 0 };
    int idx = 0;
    const char *p = str;
    while (*p && idx < 4) {
        if (*p < '0' || *p > '9') return false;
        uint32_t val = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10U + (uint32_t)(*p - '0');
            if (val > 255U) return false;
            p++;
        }
        parts[idx++] = val;
        if (*p == '.') {
            p++;
            if (*p == '\0') return false;
        } else if (*p != '\0') {
            return false;
        }
    }
    if (idx != 4) return false;
    *out_ip = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return true;
}

void net_format_ip(uint32_t ip, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    ksnprintf(buf, cap, "%u.%u.%u.%u",
              (unsigned)((ip >> 24) & 0xFFU),
              (unsigned)((ip >> 16) & 0xFFU),
              (unsigned)((ip >> 8) & 0xFFU),
              (unsigned)(ip & 0xFFU));
}

/* ---------------- ARP Cache & Framing ---------------- */

static void arp_learn(uint32_t ip, const uint8_t mac[6]) {
    if (ip == 0) return;
    for (uint32_t i = 0; i < ARP_TABLE_SIZE; i++) {
        if (g_arp[i].valid && g_arp[i].ip == ip) {
            kmemcpy(g_arp[i].mac, mac, 6);
            return;
        }
    }
    for (uint32_t i = 0; i < ARP_TABLE_SIZE; i++) {
        if (!g_arp[i].valid) {
            g_arp[i].valid = true;
            g_arp[i].ip    = ip;
            kmemcpy(g_arp[i].mac, mac, 6);
            return;
        }
    }
    g_arp[0].valid = true;
    g_arp[0].ip    = ip;
    kmemcpy(g_arp[0].mac, mac, 6);
}

static bool arp_lookup(uint32_t ip, uint8_t out_mac[6]) {
    for (uint32_t i = 0; i < ARP_TABLE_SIZE; i++) {
        if (g_arp[i].valid && g_arp[i].ip == ip) {
            kmemcpy(out_mac, g_arp[i].mac, 6);
            return true;
        }
    }
    return false;
}

static bool send_eth_frame(const uint8_t dst_mac[6], uint16_t eth_type,
                           const void *payload, size_t len) {
    if (14U + len > sizeof(g_tx_pkt)) return false;
    kmemcpy(g_tx_pkt + 0, dst_mac, 6);
    kmemcpy(g_tx_pkt + 6, g_net.mac, 6);
    wr16_be(g_tx_pkt + 12, eth_type);
    kmemcpy(g_tx_pkt + 14, payload, len);
    size_t total = 14U + len;
    if (total < 60U) {
        kmemset(g_tx_pkt + total, 0, 60U - total);
        total = 60U;
    }
    return e1000_send(g_tx_pkt, total);
}

static bool send_arp_packet(uint16_t opcode, const uint8_t dst_mac[6], uint32_t dst_ip) {
    uint8_t arp[28];
    wr16_be(arp + 0, 1U);           /* HTYPE: Ethernet */
    wr16_be(arp + 2, ETH_TYPE_IPV4);/* PTYPE: IPv4 */
    arp[4] = 6U;                    /* HLEN */
    arp[5] = 4U;                    /* PLEN */
    wr16_be(arp + 6, opcode);       /* 1=Req, 2=Reply */
    kmemcpy(arp + 8, g_net.mac, 6);
    wr32_be(arp + 14, g_net.ip);
    if (opcode == 1U) {
        kmemset(arp + 18, 0, 6);
    } else {
        kmemcpy(arp + 18, dst_mac, 6);
    }
    wr32_be(arp + 24, dst_ip);
    return send_eth_frame(dst_mac, ETH_TYPE_ARP, arp, sizeof(arp));
}

static bool send_ipv4_packet(const uint8_t dst_mac[6], uint32_t src_ip, uint32_t dst_ip,
                             uint8_t proto, const void *payload, size_t len) {
    uint8_t pkt[1500];
    if (20U + len > sizeof(pkt)) return false;

    pkt[0] = 0x45U;
    pkt[1] = 0x00U;
    wr16_be(pkt + 2, (uint16_t)(20U + len));
    wr16_be(pkt + 4, ++g_net.ip_id);
    wr16_be(pkt + 6, 0x4000U); /* DF */
    pkt[8] = 64U;              /* TTL */
    pkt[9] = proto;
    wr16_be(pkt + 10, 0U);
    wr32_be(pkt + 12, src_ip);
    wr32_be(pkt + 16, dst_ip);
    wr16_be(pkt + 10, net_checksum16(pkt, 20U));
    kmemcpy(pkt + 20, payload, len);
    return send_eth_frame(dst_mac, ETH_TYPE_IPV4, pkt, 20U + len);
}

static void handle_background_frame(const uint8_t *frame, size_t len) {
    if (len < 14U) return;
    uint16_t etype = rd16_be(frame + 12);
    if (etype == ETH_TYPE_ARP && len >= 42U) {
        const uint8_t *arp = frame + 14;
        uint16_t op = rd16_be(arp + 6);
        uint32_t spa = rd32_be(arp + 14);
        uint32_t tpa = rd32_be(arp + 24);
        arp_learn(spa, arp + 8);
        if (op == 1U && g_net.ip != 0U && tpa == g_net.ip) {
            send_arp_packet(2U, arp + 8, spa);
        }
    } else if (etype == ETH_TYPE_IPV4 && len >= 34U) {
        const uint8_t *ip = frame + 14;
        uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
        if (ihl < 20U || 14U + ihl > len) return;
        uint32_t src_ip = rd32_be(ip + 12);
        uint32_t dst_ip = rd32_be(ip + 16);
        arp_learn(src_ip, frame + 6);

        if (ip[9] == IP_PROTO_ICMP && dst_ip == g_net.ip && len >= 14U + ihl + 8U) {
            const uint8_t *icmp = ip + ihl;
            size_t icmp_len = len - (14U + ihl);
            if (icmp[0] == 8U && icmp_len <= 128U) {
                uint8_t rep[128];
                kmemcpy(rep, icmp, icmp_len);
                rep[0] = 0U; /* Echo Reply */
                wr16_be(rep + 2, 0U);
                wr16_be(rep + 2, net_checksum16(rep, icmp_len));
                send_ipv4_packet(frame + 6, g_net.ip, src_ip, IP_PROTO_ICMP, rep, icmp_len);
            }
        }
    }
}

void net_poll(void) {
    if (!g_net.present) return;
    for (int i = 0; i < 8; i++) {
        size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
        if (n == 0) break;
        handle_background_frame(g_rx_pkt, n);
    }
}

static uint32_t route_next_hop(uint32_t dst_ip) {
    if (g_net.netmask != 0U && ((dst_ip & g_net.netmask) == (g_net.ip & g_net.netmask))) {
        return dst_ip;
    }
    return (g_net.gateway != 0U) ? g_net.gateway : dst_ip;
}

static bool net_arp_resolve(uint32_t target_ip, uint8_t out_mac[6]) {
    if (arp_lookup(target_ip, out_mac)) return true;

    uint64_t start = hal_uptime_ms();
    for (int attempt = 0; attempt < 3; attempt++) {
        send_arp_packet(1U, g_bcast_mac, target_ip);
        uint64_t t0 = hal_uptime_ms();
        while (hal_uptime_ms() - t0 < 400ULL) {
            size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
            if (n > 0) {
                handle_background_frame(g_rx_pkt, n);
                if (arp_lookup(target_ip, out_mac)) return true;
            }
            hal_cpu_relax();
        }
        if (hal_uptime_ms() - start > 1500ULL) break;
    }
    return false;
}

/* ---------------- DHCP Client (DISCOVER -> OFFER -> REQUEST -> ACK) ---------------- */

static bool send_dhcp_msg(uint8_t msg_type, uint32_t xid, uint32_t req_ip, uint32_t srv_ip) {
    uint8_t udp[8 + 300];
    kmemset(udp, 0, sizeof(udp));

    uint8_t *d = udp + 8;
    d[0] = 1U;  /* BOOTREQUEST */
    d[1] = 1U;  /* Ethernet */
    d[2] = 6U;  /* MAC len */
    wr32_be(d + 4, xid);
    wr16_be(d + 10, 0x8000U); /* Broadcast flag */
    kmemcpy(d + 28, g_net.mac, 6);

    /* Magic cookie 99.130.83.99 */
    d[236] = 99U; d[237] = 130U; d[238] = 83U; d[239] = 99U;

    size_t pos = 240U;
    d[pos++] = 53U; d[pos++] = 1U; d[pos++] = msg_type;
    if (msg_type == 3U && req_ip != 0U) {
        d[pos++] = 50U; d[pos++] = 4U; wr32_be(d + pos, req_ip); pos += 4U;
        if (srv_ip != 0U) {
            d[pos++] = 54U; d[pos++] = 4U; wr32_be(d + pos, srv_ip); pos += 4U;
        }
    }
    /* Parameter request list: Subnet(1), Router(3), DNS(6) */
    d[pos++] = 55U; d[pos++] = 3U; d[pos++] = 1U; d[pos++] = 3U; d[pos++] = 6U;
    d[pos++] = 255U;

    size_t dhcp_len = (pos < 260U) ? 260U : pos;
    size_t udp_len  = 8U + dhcp_len;
    wr16_be(udp + 0, 68U);
    wr16_be(udp + 2, 67U);
    wr16_be(udp + 4, (uint16_t)udp_len);
    wr16_be(udp + 6, 0U);
    uint16_t csum = tcp_udp_checksum(0U, 0xFFFFFFFFU, IP_PROTO_UDP, udp, udp_len);
    wr16_be(udp + 6, csum ? csum : 0xFFFFU);

    return send_ipv4_packet(g_bcast_mac, 0U, 0xFFFFFFFFU, IP_PROTO_UDP, udp, udp_len);
}

static bool parse_dhcp_reply(const uint8_t *frame, size_t len, uint32_t xid,
                             uint8_t *out_type, uint32_t *out_yiaddr,
                             uint32_t *out_mask, uint32_t *out_gw,
                             uint32_t *out_dns, uint32_t *out_srv) {
    if (len < 14U + 20U + 8U + 240U) return false;
    if (rd16_be(frame + 12) != ETH_TYPE_IPV4) return false;
    const uint8_t *ip = frame + 14;
    uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
    if (ip[9] != IP_PROTO_UDP || 14U + ihl + 8U + 240U > len) return false;

    const uint8_t *udp = ip + ihl;
    if (rd16_be(udp + 0) != 67U || rd16_be(udp + 2) != 68U) return false;

    const uint8_t *d = udp + 8;
    size_t dlen = len - (14U + ihl + 8U);
    if (d[0] != 2U || rd32_be(d + 4) != xid) return false;
    if (d[236] != 99U || d[237] != 130U || d[238] != 83U || d[239] != 99U) return false;

    *out_yiaddr = rd32_be(d + 16);
    *out_type   = 0U;
    *out_mask   = 0xFFFFFF00U;
    *out_gw     = 0U;
    *out_dns    = 0U;
    *out_srv    = rd32_be(ip + 12);

    size_t pos = 240U;
    while (pos < dlen) {
        uint8_t opt = d[pos++];
        if (opt == 0U) continue;
        if (opt == 255U) break;
        if (pos >= dlen) break;
        uint8_t olen = d[pos++];
        if (pos + olen > dlen) break;
        if (opt == 53U && olen >= 1U) *out_type = d[pos];
        else if (opt == 1U && olen >= 4U)  *out_mask = rd32_be(d + pos);
        else if (opt == 3U && olen >= 4U)  *out_gw   = rd32_be(d + pos);
        else if (opt == 6U && olen >= 4U)  *out_dns  = rd32_be(d + pos);
        else if (opt == 54U && olen >= 4U) *out_srv  = rd32_be(d + pos);
        pos += olen;
    }
    return (*out_type != 0U);
}

bool net_dhcp(void) {
    if (!g_net.present) return false;
    uint32_t xid = 0x52455800U ^ (uint32_t)(hal_read_cycles() & 0xFFFFU);

    uint32_t offered_ip = 0, mask = 0, gw = 0, dns = 0, srv = 0;
    bool got_offer = false;

    for (int attempt = 0; attempt < 2 && !got_offer; attempt++) {
        send_dhcp_msg(1U, xid, 0U, 0U); /* DISCOVER */
        uint64_t t0 = hal_uptime_ms();
        while (hal_uptime_ms() - t0 < 1200ULL) {
            size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
            if (n > 0) {
                uint8_t mt = 0;
                if (parse_dhcp_reply(g_rx_pkt, n, xid, &mt, &offered_ip, &mask, &gw, &dns, &srv) && mt == 2U) {
                    got_offer = true;
                    break;
                }
                handle_background_frame(g_rx_pkt, n);
            }
            hal_cpu_relax();
        }
    }
    if (!got_offer || offered_ip == 0U) return false;

    bool got_ack = false;
    for (int attempt = 0; attempt < 2 && !got_ack; attempt++) {
        send_dhcp_msg(3U, xid, offered_ip, srv); /* REQUEST */
        uint64_t t0 = hal_uptime_ms();
        while (hal_uptime_ms() - t0 < 1200ULL) {
            size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
            if (n > 0) {
                uint8_t mt = 0;
                uint32_t ack_ip = 0, amask = 0, agw = 0, adns = 0, asrv = 0;
                if (parse_dhcp_reply(g_rx_pkt, n, xid, &mt, &ack_ip, &amask, &agw, &adns, &asrv) && mt == 5U) {
                    g_net.ip      = ack_ip;
                    g_net.netmask = amask;
                    g_net.gateway = agw;
                    g_net.dns     = adns;
                    g_net.dhcp_ok = true;
                    got_ack = true;
                    break;
                }
                handle_background_frame(g_rx_pkt, n);
            }
            hal_cpu_relax();
        }
    }
    return got_ack;
}

/* ---------------- ICMP Ping ---------------- */

bool net_ping(uint32_t dst_ip, uint32_t *out_rtt_ms) {
    if (!g_net.present || g_net.ip == 0U) return false;

    uint32_t hop = route_next_hop(dst_ip);
    uint8_t dst_mac[6];
    if (!net_arp_resolve(hop, dst_mac)) return false;

    uint16_t id  = 0x5258U;
    uint16_t seq = ++g_net.icmp_seq;
    uint8_t icmp[40];
    kmemset(icmp, 0, sizeof(icmp));
    icmp[0] = 8U; /* Echo Request */
    icmp[1] = 0U;
    wr16_be(icmp + 4, id);
    wr16_be(icmp + 6, seq);
    kmemcpy(icmp + 8, "REXOS-PING-V04", 14);
    wr16_be(icmp + 2, net_checksum16(icmp, sizeof(icmp)));

    uint64_t t0 = hal_uptime_ms();
    if (!send_ipv4_packet(dst_mac, g_net.ip, dst_ip, IP_PROTO_ICMP, icmp, sizeof(icmp))) {
        return false;
    }

    while (hal_uptime_ms() - t0 < 2000ULL) {
        size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
        if (n > 0) {
            if (n >= 14U + 20U + 8U && rd16_be(g_rx_pkt + 12) == ETH_TYPE_IPV4) {
                const uint8_t *ip = g_rx_pkt + 14;
                uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
                if (ip[9] == IP_PROTO_ICMP && rd32_be(ip + 12) == dst_ip && 14U + ihl + 8U <= n) {
                    const uint8_t *ic = ip + ihl;
                    if (ic[0] == 0U && rd16_be(ic + 4) == id && rd16_be(ic + 6) == seq) {
                        if (out_rtt_ms) *out_rtt_ms = (uint32_t)(hal_uptime_ms() - t0);
                        return true;
                    }
                }
            }
            handle_background_frame(g_rx_pkt, n);
        }
        hal_cpu_relax();
    }
    return false;
}

/* ---------------- TCP Client (HTTP/1.0 GET) ---------------- */

static bool send_tcp_seg(const uint8_t dst_mac[6], uint32_t dst_ip,
                         uint16_t src_port, uint16_t dst_port,
                         uint32_t seq, uint32_t ack, uint8_t flags,
                         const void *payload, size_t plen) {
    uint8_t seg[1460];
    if (20U + plen > sizeof(seg)) return false;

    wr16_be(seg + 0, src_port);
    wr16_be(seg + 2, dst_port);
    wr32_be(seg + 4, seq);
    wr32_be(seg + 8, ack);
    seg[12] = 0x50U; /* 5 words = 20 bytes */
    seg[13] = flags;
    wr16_be(seg + 14, 16384U); /* Window */
    wr16_be(seg + 16, 0U);     /* Checksum */
    wr16_be(seg + 18, 0U);     /* Urgent */
    if (plen > 0) {
        kmemcpy(seg + 20, payload, plen);
    }
    wr16_be(seg + 16, tcp_udp_checksum(g_net.ip, dst_ip, IP_PROTO_TCP, seg, 20U + plen));
    return send_ipv4_packet(dst_mac, g_net.ip, dst_ip, IP_PROTO_TCP, seg, 20U + plen);
}

ssize_t net_http_get(uint32_t dst_ip, uint16_t port, const char *path, char *out_buf, size_t out_cap) {
    if (!g_net.present || g_net.ip == 0U || !path || !out_buf || out_cap == 0) return -1;

    uint32_t hop = route_next_hop(dst_ip);
    uint8_t dst_mac[6];
    if (!net_arp_resolve(hop, dst_mac)) return -1;

    uint16_t src_port = (uint16_t)(49152U + (++g_net.tcp_ephem & 0x1FFFU));
    uint32_t my_seq   = 0x10000000U + (uint32_t)(hal_read_cycles() & 0xFFFFU);
    uint32_t peer_seq = 0U;

    /* 1. SYN */
    if (!send_tcp_seg(dst_mac, dst_ip, src_port, port, my_seq, 0U, TCP_SYN, NULL, 0U)) {
        return -1;
    }

    /* 2. Wait for SYN-ACK */
    bool connected = false;
    uint64_t t0 = hal_uptime_ms();
    while (hal_uptime_ms() - t0 < 2000ULL) {
        size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
        if (n > 0) {
            if (n >= 14U + 20U + 20U && rd16_be(g_rx_pkt + 12) == ETH_TYPE_IPV4) {
                const uint8_t *ip = g_rx_pkt + 14;
                uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
                if (ip[9] == IP_PROTO_TCP && rd32_be(ip + 12) == dst_ip && 14U + ihl + 20U <= n) {
                    const uint8_t *tcp = ip + ihl;
                    if (rd16_be(tcp + 0) == port && rd16_be(tcp + 2) == src_port) {
                        uint8_t fl = tcp[13];
                        if (fl & TCP_RST) return -1;
                        if ((fl & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) &&
                            rd32_be(tcp + 8) == my_seq + 1U) {
                            my_seq   += 1U;
                            peer_seq  = rd32_be(tcp + 4) + 1U;
                            connected = true;
                            break;
                        }
                    }
                }
            }
            handle_background_frame(g_rx_pkt, n);
        }
        hal_cpu_relax();
    }
    if (!connected) return -1;

    /* 3. ACK + HTTP GET request */
    send_tcp_seg(dst_mac, dst_ip, src_port, port, my_seq, peer_seq, TCP_ACK, NULL, 0U);

    char req[256];
    int rlen = ksnprintf(req, sizeof(req),
        "GET %s HTTP/1.0\r\nHost: rexos\r\nUser-Agent: RexOS/0.4.0\r\nConnection: close\r\n\r\n",
        path);
    if (rlen <= 0) return -1;

    send_tcp_seg(dst_mac, dst_ip, src_port, port, my_seq, peer_seq, (uint8_t)(TCP_PSH | TCP_ACK), req, (size_t)rlen);
    my_seq += (uint32_t)rlen;

    /* 4. Receive HTTP response until FIN/RST or idle timeout */
    size_t total = 0;
    uint64_t last_rx = hal_uptime_ms();
    bool got_fin = false;

    while (!got_fin && (hal_uptime_ms() - last_rx < (total > 0 ? 400ULL : 2500ULL))) {
        size_t n = e1000_poll_rx(g_rx_pkt, sizeof(g_rx_pkt));
        if (n > 0) {
            if (n >= 14U + 20U + 20U && rd16_be(g_rx_pkt + 12) == ETH_TYPE_IPV4) {
                const uint8_t *ip = g_rx_pkt + 14;
                uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
                uint16_t ip_tot = rd16_be(ip + 2);
                if (ip[9] == IP_PROTO_TCP && rd32_be(ip + 12) == dst_ip &&
                    ip_tot >= ihl + 20U && 14U + ip_tot <= n) {
                    const uint8_t *tcp = ip + ihl;
                    if (rd16_be(tcp + 0) == port && rd16_be(tcp + 2) == src_port) {
                        uint8_t doff = (uint8_t)(((tcp[12] >> 4) & 0x0FU) * 4U);
                        uint8_t fl   = tcp[13];
                        uint32_t seg_seq = rd32_be(tcp + 4);
                        size_t dlen = (ip_tot > ihl + doff) ? (size_t)(ip_tot - ihl - doff) : 0U;

                        if (dlen > 0 && seg_seq == peer_seq) {
                            size_t copy = dlen;
                            if (total + copy > out_cap - 1U) {
                                copy = (out_cap - 1U) - total;
                            }
                            if (copy > 0) {
                                kmemcpy(out_buf + total, tcp + doff, copy);
                                total += copy;
                            }
                            peer_seq += (uint32_t)dlen;
                            last_rx = hal_uptime_ms();
                            send_tcp_seg(dst_mac, dst_ip, src_port, port, my_seq, peer_seq, TCP_ACK, NULL, 0U);
                        }
                        if (fl & TCP_FIN) {
                            peer_seq += 1U;
                            send_tcp_seg(dst_mac, dst_ip, src_port, port, my_seq, peer_seq, (uint8_t)(TCP_FIN | TCP_ACK), NULL, 0U);
                            got_fin = true;
                        } else if (fl & TCP_RST) {
                            got_fin = true;
                        }
                    }
                }
            } else {
                handle_background_frame(g_rx_pkt, n);
            }
        }
        hal_cpu_relax();
    }

    if (!got_fin) {
        send_tcp_seg(dst_mac, dst_ip, src_port, port, my_seq, peer_seq, (uint8_t)(TCP_FIN | TCP_ACK), NULL, 0U);
    }

    out_buf[total] = '\0';
    return (ssize_t)total;
}

bool net_init(void) {
    kmemset(&g_net, 0, sizeof(g_net));
    kmemset(g_arp, 0, sizeof(g_arp));

    if (!e1000_init()) {
        return false;
    }
    g_net.present = true;
    g_net.link_up = true;
    e1000_get_mac(g_net.mac);

    /* Attempt automatic DHCP lease acquisition */
    net_dhcp();
    return true;
}

bool net_is_present(void) {
    return g_net.present;
}

void net_get_info(net_info_t *out) {
    if (!out) return;
    kmemset(out, 0, sizeof(*out));
    out->present = g_net.present;
    out->link_up = g_net.link_up;
    out->dhcp_ok = g_net.dhcp_ok;
    kmemcpy(out->mac, g_net.mac, 6);
    out->ip      = g_net.ip;
    out->netmask = g_net.netmask;
    out->gateway = g_net.gateway;
    out->dns     = g_net.dns;
    e1000_get_stats(&out->tx_packets, &out->rx_packets, &out->tx_bytes, &out->rx_bytes);
}
