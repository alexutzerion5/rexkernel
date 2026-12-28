#include <rex/net.h>
#include <rex/pci.h>
#include <rex/hal.h>
#include <rex/sync.h>

/* ============================================================================
 * Intel 82540EM (E1000, PCI 8086:100E) Bare-Metal NIC Driver
 * ============================================================================ */

#if defined(__x86_64__)

#define E1000_REG_CTRL   0x0000U
#define E1000_REG_STATUS 0x0008U
#define E1000_REG_EERD   0x0014U
#define E1000_REG_IMS    0x00D0U
#define E1000_REG_IMC    0x00D8U
#define E1000_REG_RCTL   0x0100U
#define E1000_REG_TCTL   0x0400U
#define E1000_REG_TIPG   0x0410U
#define E1000_REG_RDBAL  0x2800U
#define E1000_REG_RDBAH  0x2804U
#define E1000_REG_RDLEN  0x2808U
#define E1000_REG_RDH    0x2810U
#define E1000_REG_RDT    0x2818U
#define E1000_REG_TDBAL  0x3800U
#define E1000_REG_TDBAH  0x3804U
#define E1000_REG_TDLEN  0x3808U
#define E1000_REG_TDH    0x3810U
#define E1000_REG_TDT    0x3818U
#define E1000_REG_MTA    0x5200U
#define E1000_REG_RAL0   0x5400U
#define E1000_REG_RAH0   0x5404U

#define E1000_RX_DESC_CNT 32U
#define E1000_TX_DESC_CNT 32U
#define E1000_BUF_SIZE    2048U

typedef struct __attribute__((packed, aligned(16))) e1000_rx_desc {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct __attribute__((packed, aligned(16))) e1000_tx_desc {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} e1000_tx_desc_t;

static volatile uint32_t *g_mmio = NULL;
static bool               g_present = false;
static uint8_t            g_mac[6];
static uint32_t           g_rx_cur = 0;
static uint32_t           g_tx_cur = 0;
static uint64_t           g_tx_pkts = 0, g_rx_pkts = 0, g_tx_bytes = 0, g_rx_bytes = 0;
static rex_spinlock_t     g_nic_lock;

static e1000_rx_desc_t g_rx_ring[E1000_RX_DESC_CNT] __attribute__((aligned(16)));
static e1000_tx_desc_t g_tx_ring[E1000_TX_DESC_CNT] __attribute__((aligned(16)));
static uint8_t         g_rx_bufs[E1000_RX_DESC_CNT][E1000_BUF_SIZE] __attribute__((aligned(16)));
static uint8_t         g_tx_bufs[E1000_TX_DESC_CNT][E1000_BUF_SIZE] __attribute__((aligned(16)));

static inline uint32_t mmio_r(uint32_t reg) {
    return g_mmio[reg / 4U];
}

static inline void mmio_w(uint32_t reg, uint32_t val) {
    g_mmio[reg / 4U] = val;
}

static bool eeprom_read16(uint8_t addr, uint16_t *out) {
    mmio_w(E1000_REG_EERD, 1U | ((uint32_t)addr << 8));
    for (uint32_t i = 0; i < 100000U; i++) {
        uint32_t v = mmio_r(E1000_REG_EERD);
        if ((v & (1U << 4)) != 0U) {
            *out = (uint16_t)((v >> 16) & 0xFFFFU);
            return true;
        }
        hal_cpu_relax();
    }
    return false;
}

bool e1000_init(void) {
    rex_spin_init(&g_nic_lock);
    g_present = false;
    g_mmio = NULL;
    g_tx_pkts = g_rx_pkts = g_tx_bytes = g_rx_bytes = 0;

    const pci_device_t *dev = pci_find_device(0x8086U, 0x100EU);
    if (!dev) dev = pci_find_device(0x8086U, 0x100FU);
    if (!dev) dev = pci_find_device(0x8086U, 0x10D3U);
    if (!dev) return false;

    uint32_t bar0 = dev->bar[0];
    if ((bar0 & 1U) != 0U) return false; /* must be MMIO */
    uintptr_t mmio_phys = (uintptr_t)(bar0 & ~0x0FU);
    if (mmio_phys == 0 || mmio_phys >= 0x100000000ULL) return false;

    pci_enable_bus_master(dev);
    g_mmio = (volatile uint32_t *)mmio_phys;

    /* Disable interrupts (we poll cleanly) and set link up */
    mmio_w(E1000_REG_IMC, 0xFFFFFFFFU);
    uint32_t ctrl = mmio_r(E1000_REG_CTRL);
    mmio_w(E1000_REG_CTRL, ctrl | (1U << 6)); /* SLU */

    /* Read MAC from EEPROM, fallback to RAL0/RAH0 */
    uint16_t w0 = 0, w1 = 0, w2 = 0;
    if (eeprom_read16(0U, &w0) && eeprom_read16(1U, &w1) && eeprom_read16(2U, &w2) &&
        (w0 != 0xFFFFU || w1 != 0xFFFFU)) {
        g_mac[0] = (uint8_t)(w0 & 0xFFU);
        g_mac[1] = (uint8_t)(w0 >> 8);
        g_mac[2] = (uint8_t)(w1 & 0xFFU);
        g_mac[3] = (uint8_t)(w1 >> 8);
        g_mac[4] = (uint8_t)(w2 & 0xFFU);
        g_mac[5] = (uint8_t)(w2 >> 8);
    } else {
        uint32_t ral = mmio_r(E1000_REG_RAL0);
        uint32_t rah = mmio_r(E1000_REG_RAH0);
        g_mac[0] = (uint8_t)(ral & 0xFFU);
        g_mac[1] = (uint8_t)((ral >> 8) & 0xFFU);
        g_mac[2] = (uint8_t)((ral >> 16) & 0xFFU);
        g_mac[3] = (uint8_t)((ral >> 24) & 0xFFU);
        g_mac[4] = (uint8_t)(rah & 0xFFU);
        g_mac[5] = (uint8_t)((rah >> 8) & 0xFFU);
    }

    /* Program RAL0/RAH0 with AV bit */
    uint32_t ral_val = (uint32_t)g_mac[0] | ((uint32_t)g_mac[1] << 8) |
                       ((uint32_t)g_mac[2] << 16) | ((uint32_t)g_mac[3] << 24);
    uint32_t rah_val = (uint32_t)g_mac[4] | ((uint32_t)g_mac[5] << 8) | (1U << 31);
    mmio_w(E1000_REG_RAL0, ral_val);
    mmio_w(E1000_REG_RAH0, rah_val);

    /* Clear multicast table */
    for (uint32_t i = 0; i < 128U; i++) {
        mmio_w(E1000_REG_MTA + i * 4U, 0U);
    }

    /* Initialize RX ring */
    kmemset(g_rx_ring, 0, sizeof(g_rx_ring));
    for (uint32_t i = 0; i < E1000_RX_DESC_CNT; i++) {
        g_rx_ring[i].addr   = (uint64_t)(uintptr_t)&g_rx_bufs[i][0];
        g_rx_ring[i].status = 0U;
    }
    uintptr_t rx_phys = (uintptr_t)&g_rx_ring[0];
    mmio_w(E1000_REG_RDBAL, (uint32_t)(rx_phys & 0xFFFFFFFFULL));
    mmio_w(E1000_REG_RDBAH, (uint32_t)((uint64_t)rx_phys >> 32));
    mmio_w(E1000_REG_RDLEN, (uint32_t)sizeof(g_rx_ring));
    mmio_w(E1000_REG_RDH, 0U);
    mmio_w(E1000_REG_RDT, E1000_RX_DESC_CNT - 1U);
    g_rx_cur = 0U;

    /* RCTL: EN(1<<1) | BAM(1<<15) | BSIZE_2048(0<<16) | SECRC(1<<26) */
    mmio_w(E1000_REG_RCTL, (1U << 1) | (1U << 15) | (1U << 26));

    /* Initialize TX ring */
    kmemset(g_tx_ring, 0, sizeof(g_tx_ring));
    for (uint32_t i = 0; i < E1000_TX_DESC_CNT; i++) {
        g_tx_ring[i].addr   = (uint64_t)(uintptr_t)&g_tx_bufs[i][0];
        g_tx_ring[i].status = 1U; /* DD */
    }
    uintptr_t tx_phys = (uintptr_t)&g_tx_ring[0];
    mmio_w(E1000_REG_TDBAL, (uint32_t)(tx_phys & 0xFFFFFFFFULL));
    mmio_w(E1000_REG_TDBAH, (uint32_t)((uint64_t)tx_phys >> 32));
    mmio_w(E1000_REG_TDLEN, (uint32_t)sizeof(g_tx_ring));
    mmio_w(E1000_REG_TDH, 0U);
    mmio_w(E1000_REG_TDT, 0U);
    g_tx_cur = 0U;

    /* TCTL: EN(1<<1) | PSP(1<<3) | CT(0x0F<<4) | COLD(0x40<<12) */
    mmio_w(E1000_REG_TCTL, (1U << 1) | (1U << 3) | (0x0FU << 4) | (0x40U << 12));
    mmio_w(E1000_REG_TIPG, 0x0060200AU);

    g_present = true;
    return true;
}

bool e1000_is_present(void) {
    return g_present;
}

void e1000_get_mac(uint8_t out_mac[6]) {
    if (!out_mac) return;
    kmemcpy(out_mac, g_mac, 6);
}

bool e1000_send(const void *frame, size_t len) {
    if (!g_present || !frame || len == 0 || len > E1000_BUF_SIZE) return false;

    rex_spin_lock(&g_nic_lock);
    uint32_t idx = g_tx_cur;
    kmemcpy(g_tx_bufs[idx], frame, len);
    g_tx_ring[idx].length = (uint16_t)len;
    g_tx_ring[idx].cmd    = (uint8_t)((1U << 0) | (1U << 1) | (1U << 3)); /* EOP | IFCS | RS */
    g_tx_ring[idx].status = 0U;

    g_tx_cur = (idx + 1U) % E1000_TX_DESC_CNT;
    rex_compiler_barrier();
    mmio_w(E1000_REG_TDT, g_tx_cur);

    bool ok = false;
    for (uint32_t i = 0; i < 500000U; i++) {
        rex_compiler_barrier();
        if ((g_tx_ring[idx].status & 1U) != 0U) {
            ok = true;
            break;
        }
        hal_cpu_relax();
    }

    if (ok) {
        g_tx_pkts++;
        g_tx_bytes += len;
    }
    rex_spin_unlock(&g_nic_lock);
    return ok;
}

size_t e1000_poll_rx(void *buf, size_t cap) {
    if (!g_present || !buf || cap == 0) return 0;

    rex_spin_lock(&g_nic_lock);
    uint32_t idx = g_rx_cur;
    rex_compiler_barrier();
    if ((g_rx_ring[idx].status & 1U) == 0U) {
        rex_spin_unlock(&g_nic_lock);
        return 0;
    }

    size_t len = g_rx_ring[idx].length;
    if (len > E1000_BUF_SIZE) len = E1000_BUF_SIZE;
    size_t copy = (len < cap) ? len : cap;
    kmemcpy(buf, g_rx_bufs[idx], copy);

    g_rx_ring[idx].status = 0U;
    g_rx_cur = (idx + 1U) % E1000_RX_DESC_CNT;
    rex_compiler_barrier();
    mmio_w(E1000_REG_RDT, idx);

    g_rx_pkts++;
    g_rx_bytes += len;
    rex_spin_unlock(&g_nic_lock);
    return copy;
}

void e1000_get_stats(uint64_t *tx_pkt, uint64_t *rx_pkt, uint64_t *tx_b, uint64_t *rx_b) {
    if (tx_pkt) *tx_pkt = g_tx_pkts;
    if (rx_pkt) *rx_pkt = g_rx_pkts;
    if (tx_b)   *tx_b   = g_tx_bytes;
    if (rx_b)   *rx_b   = g_rx_bytes;
}

#else /* !__x86_64__ */

bool   e1000_init(void) { return false; }
bool   e1000_is_present(void) { return false; }
void   e1000_get_mac(uint8_t out_mac[6]) { if (out_mac) kmemset(out_mac, 0, 6); }
bool   e1000_send(const void *frame, size_t len) { REX_UNUSED(frame); REX_UNUSED(len); return false; }
size_t e1000_poll_rx(void *buf, size_t cap) { REX_UNUSED(buf); REX_UNUSED(cap); return 0; }
void   e1000_get_stats(uint64_t *a, uint64_t *b, uint64_t *c, uint64_t *d) {
    if (a) *a = 0;
    if (b) *b = 0;
    if (c) *c = 0;
    if (d) *d = 0;
}

#endif
