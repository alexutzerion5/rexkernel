#pragma once

#include <rex/types.h>

typedef struct net_info {
    bool     present;
    bool     link_up;
    bool     dhcp_ok;
    uint8_t  mac[6];
    uint32_t ip;       /* host byte order: (a<<24)|(b<<16)|(c<<8)|d */
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns;
    uint64_t tx_packets;
    uint64_t rx_packets;
    uint64_t tx_bytes;
    uint64_t rx_bytes;
} net_info_t;

/* Low-level Intel E1000 NIC driver */
bool   e1000_init(void);
bool   e1000_is_present(void);
void   e1000_get_mac(uint8_t out_mac[6]);
bool   e1000_send(const void *frame, size_t len);
size_t e1000_poll_rx(void *buf, size_t cap);
void   e1000_get_stats(uint64_t *tx_pkt, uint64_t *rx_pkt, uint64_t *tx_b, uint64_t *rx_b);

/* High-level ARP/IPv4/ICMP/UDP/DHCP/TCP network stack */
bool     net_init(void);
bool     net_is_present(void);
void     net_get_info(net_info_t *out);
void     net_poll(void);
bool     net_dhcp(void);
bool     net_ping(uint32_t dst_ip, uint32_t *out_rtt_ms);
ssize_t  net_http_get(uint32_t dst_ip, uint16_t port, const char *path, char *out_buf, size_t out_cap);

/* Helpers */
bool     net_parse_ip(const char *str, uint32_t *out_ip);
void     net_format_ip(uint32_t ip, char *buf, size_t cap);
uint16_t net_checksum16(const void *data, size_t len);
