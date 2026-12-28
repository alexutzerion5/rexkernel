#include <rex/blk.h>
#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/sync.h>

/* ============================================================================
 * Block Device Driver: ATA PIO (x86_64) + In-Memory FAT32 RAM-Disk Fallback
 * ============================================================================ */

static blk_info_t     g_blk;
static rex_spinlock_t g_blk_lock;

#define RAMDISK_SECTORS 512U
static uint8_t g_ramdisk[RAMDISK_SECTORS * BLK_SECTOR_SIZE];

static inline void wr16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void wr32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void ramdisk_format_fat32(void) {
    kmemset(g_ramdisk, 0, sizeof(g_ramdisk));

    uint8_t *bpb = g_ramdisk;
    bpb[0] = 0xEB; bpb[1] = 0x58; bpb[2] = 0x90;
    kmemcpy(bpb + 3, "REXOS04 ", 8);
    wr16_le(bpb + 11, 512U);
    bpb[13] = 1U;
    wr16_le(bpb + 14, 32U);
    bpb[16] = 2U;
    wr16_le(bpb + 17, 0U);
    wr16_le(bpb + 19, 0U);
    bpb[21] = 0xF8U;
    wr16_le(bpb + 22, 0U);
    wr16_le(bpb + 24, 63U);
    wr16_le(bpb + 26, 16U);
    wr32_le(bpb + 28, 0U);
    wr32_le(bpb + 32, RAMDISK_SECTORS);
    wr32_le(bpb + 36, 4U);
    wr16_le(bpb + 40, 0U);
    wr16_le(bpb + 42, 0U);
    wr32_le(bpb + 44, 2U);
    wr16_le(bpb + 48, 1U);
    wr16_le(bpb + 50, 6U);
    bpb[64] = 0x80U;
    bpb[66] = 0x29U;
    wr32_le(bpb + 67, 0x52455834U);
    kmemcpy(bpb + 71, "REXOSRAM   ", 11);
    kmemcpy(bpb + 82, "FAT32   ", 8);
    bpb[510] = 0x55U;
    bpb[511] = 0xAAU;

    uint8_t *fat1 = g_ramdisk + 32U * BLK_SECTOR_SIZE;
    uint8_t *fat2 = g_ramdisk + 36U * BLK_SECTOR_SIZE;
    wr32_le(fat1 + 0, 0x0FFFFFF8U);
    wr32_le(fat1 + 4, 0x0FFFFFFFU);
    wr32_le(fat1 + 8, 0x0FFFFFFFU);
    kmemcpy(fat2, fat1, 12);
}

#if defined(__x86_64__)

static uint16_t g_ata_base = 0x1F0U;
static uint16_t g_ata_ctrl = 0x3F6U;
static uint8_t  g_ata_slave = 0U;

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline uint16_t inw(uint16_t port) {
    uint16_t v;
    __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void outw(uint16_t port, uint16_t val) {
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

#define ATA_REG_DATA     0U
#define ATA_REG_ERR      1U
#define ATA_REG_SECCNT   2U
#define ATA_REG_LBA0     3U
#define ATA_REG_LBA1     4U
#define ATA_REG_LBA2     5U
#define ATA_REG_DEVSEL   6U
#define ATA_REG_STATUS   7U
#define ATA_REG_CMD      7U

#define ATA_SR_ERR  0x01U
#define ATA_SR_DRQ  0x08U
#define ATA_SR_DF   0x20U
#define ATA_SR_DRDY 0x40U
#define ATA_SR_BSY  0x80U

#define ATA_CMD_READ_PIO     0x20U
#define ATA_CMD_READ_PIO_EXT 0x24U
#define ATA_CMD_WRITE_PIO    0x30U
#define ATA_CMD_WRITE_EXT    0x34U
#define ATA_CMD_CACHE_FLUSH  0xE7U
#define ATA_CMD_IDENTIFY     0xECU

static void ata_delay_400ns(uint16_t ctrl) {
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
}

static bool ata_wait_not_busy(uint16_t base) {
    for (uint32_t i = 0; i < 1000000U; i++) {
        uint8_t st = inb((uint16_t)(base + ATA_REG_STATUS));
        if ((st & ATA_SR_BSY) == 0U) return true;
        hal_cpu_relax();
    }
    return false;
}

static bool ata_wait_drq(uint16_t base) {
    for (uint32_t i = 0; i < 1000000U; i++) {
        uint8_t st = inb((uint16_t)(base + ATA_REG_STATUS));
        if ((st & ATA_SR_BSY) != 0U) {
            hal_cpu_relax();
            continue;
        }
        if ((st & (ATA_SR_ERR | ATA_SR_DF)) != 0U) return false;
        if ((st & ATA_SR_DRQ) != 0U) return true;
        hal_cpu_relax();
    }
    return false;
}

static bool ata_probe_bus(uint16_t base, uint16_t ctrl, uint8_t slave) {
    outb((uint16_t)(base + ATA_REG_DEVSEL), (uint8_t)(0xA0U | (slave << 4)));
    ata_delay_400ns(ctrl);

    uint8_t st = inb((uint16_t)(base + ATA_REG_STATUS));
    if (st == 0xFFU) return false;

    outb((uint16_t)(base + ATA_REG_SECCNT), 0U);
    outb((uint16_t)(base + ATA_REG_LBA0), 0U);
    outb((uint16_t)(base + ATA_REG_LBA1), 0U);
    outb((uint16_t)(base + ATA_REG_LBA2), 0U);
    outb((uint16_t)(base + ATA_REG_CMD), ATA_CMD_IDENTIFY);
    ata_delay_400ns(ctrl);

    st = inb((uint16_t)(base + ATA_REG_STATUS));
    if (st == 0U || st == 0xFFU) return false;

    if (!ata_wait_not_busy(base)) return false;

    if (inb((uint16_t)(base + ATA_REG_LBA1)) != 0U ||
        inb((uint16_t)(base + ATA_REG_LBA2)) != 0U) {
        return false;
    }

    if (!ata_wait_drq(base)) return false;

    uint16_t id[256];
    for (int i = 0; i < 256; i++) {
        id[i] = inw((uint16_t)(base + ATA_REG_DATA));
    }

    for (int i = 0; i < 20; i++) {
        uint16_t w = id[27 + i];
        g_blk.model[i * 2]     = (char)((w >> 8) & 0xFFU);
        g_blk.model[i * 2 + 1] = (char)(w & 0xFFU);
    }
    g_blk.model[40] = '\0';
    for (int i = 39; i >= 0 && g_blk.model[i] == ' '; i--) {
        g_blk.model[i] = '\0';
    }

    uint64_t lba28 = (uint64_t)id[60] | ((uint64_t)id[61] << 16);
    uint64_t lba48 = (uint64_t)id[100] |
                     ((uint64_t)id[101] << 16) |
                     ((uint64_t)id[102] << 32) |
                     ((uint64_t)id[103] << 48);
    g_blk.sector_count = (lba48 > lba28) ? lba48 : lba28;
    if (g_blk.sector_count == 0) return false;

    g_ata_base  = base;
    g_ata_ctrl  = ctrl;
    g_ata_slave = slave;
    g_blk.present    = true;
    g_blk.is_ramdisk = false;
    return true;
}

static bool ata_rw_sector(uint64_t lba, bool write, void *buf) {
    if (!ata_wait_not_busy(g_ata_base)) return false;

    if (lba <= 0x0FFFFFFFULL) {
        outb((uint16_t)(g_ata_base + ATA_REG_DEVSEL),
             (uint8_t)(0xE0U | (g_ata_slave << 4) | ((lba >> 24) & 0x0FU)));
        ata_delay_400ns(g_ata_ctrl);
        outb((uint16_t)(g_ata_base + ATA_REG_SECCNT), 1U);
        outb((uint16_t)(g_ata_base + ATA_REG_LBA0), (uint8_t)(lba & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_LBA1), (uint8_t)((lba >> 8) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_LBA2), (uint8_t)((lba >> 16) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_CMD), write ? ATA_CMD_WRITE_PIO : ATA_CMD_READ_PIO);
    } else {
        outb((uint16_t)(g_ata_base + ATA_REG_DEVSEL),
             (uint8_t)(0x40U | (g_ata_slave << 4)));
        ata_delay_400ns(g_ata_ctrl);
        outb((uint16_t)(g_ata_base + ATA_REG_SECCNT), 0U);
        outb((uint16_t)(g_ata_base + ATA_REG_LBA0), (uint8_t)((lba >> 24) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_LBA1), (uint8_t)((lba >> 32) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_LBA2), (uint8_t)((lba >> 40) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_SECCNT), 1U);
        outb((uint16_t)(g_ata_base + ATA_REG_LBA0), (uint8_t)(lba & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_LBA1), (uint8_t)((lba >> 8) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_LBA2), (uint8_t)((lba >> 16) & 0xFFU));
        outb((uint16_t)(g_ata_base + ATA_REG_CMD), write ? ATA_CMD_WRITE_EXT : ATA_CMD_READ_PIO_EXT);
    }

    ata_delay_400ns(g_ata_ctrl);
    if (!ata_wait_drq(g_ata_base)) return false;

    uint8_t *p = (uint8_t *)buf;
    if (write) {
        for (int i = 0; i < 256; i++) {
            uint16_t w = (uint16_t)p[i * 2] | ((uint16_t)p[i * 2 + 1] << 8);
            outw((uint16_t)(g_ata_base + ATA_REG_DATA), w);
        }
    } else {
        for (int i = 0; i < 256; i++) {
            uint16_t w = inw((uint16_t)(g_ata_base + ATA_REG_DATA));
            p[i * 2]     = (uint8_t)(w & 0xFFU);
            p[i * 2 + 1] = (uint8_t)((w >> 8) & 0xFFU);
        }
    }
    return true;
}

#endif /* __x86_64__ */

bool blk_init(void) {
    rex_spin_init(&g_blk_lock);
    kmemset(&g_blk, 0, sizeof(g_blk));

#if defined(__x86_64__)
    if (ata_probe_bus(0x1F0U, 0x3F6U, 0U) ||
        ata_probe_bus(0x1F0U, 0x3F6U, 1U) ||
        ata_probe_bus(0x170U, 0x376U, 0U) ||
        ata_probe_bus(0x170U, 0x376U, 1U)) {
        return true;
    }
#endif

    ramdisk_format_fat32();
    g_blk.present      = true;
    g_blk.is_ramdisk   = true;
    g_blk.sector_count = RAMDISK_SECTORS;
    kstrcpy(g_blk.model, "RexOS FAT32 RAM-Disk");
    return true;
}

bool blk_is_present(void) {
    return g_blk.present;
}

void blk_get_info(blk_info_t *out) {
    if (!out) return;
    *out = g_blk;
}

bool blk_read(uint64_t lba, uint32_t count, void *buf) {
    if (!g_blk.present || !buf || count == 0) return false;
    if (lba + count > g_blk.sector_count) return false;

    rex_spin_lock(&g_blk_lock);
    bool ok = true;
    if (g_blk.is_ramdisk) {
        kmemcpy(buf, g_ramdisk + lba * BLK_SECTOR_SIZE, (size_t)count * BLK_SECTOR_SIZE);
    } else {
#if defined(__x86_64__)
        uint8_t *dst = (uint8_t *)buf;
        for (uint32_t i = 0; i < count; i++) {
            if (!ata_rw_sector(lba + i, false, dst + (size_t)i * BLK_SECTOR_SIZE)) {
                ok = false;
                break;
            }
        }
#else
        ok = false;
#endif
    }
    rex_spin_unlock(&g_blk_lock);
    return ok;
}

bool blk_write(uint64_t lba, uint32_t count, const void *buf) {
    if (!g_blk.present || !buf || count == 0) return false;
    if (lba + count > g_blk.sector_count) return false;

    rex_spin_lock(&g_blk_lock);
    bool ok = true;
    if (g_blk.is_ramdisk) {
        kmemcpy(g_ramdisk + lba * BLK_SECTOR_SIZE, buf, (size_t)count * BLK_SECTOR_SIZE);
    } else {
#if defined(__x86_64__)
        const uint8_t *src = (const uint8_t *)buf;
        for (uint32_t i = 0; i < count; i++) {
            if (!ata_rw_sector(lba + i, true, (void *)(src + (size_t)i * BLK_SECTOR_SIZE))) {
                ok = false;
                break;
            }
        }
#else
        ok = false;
#endif
    }
    rex_spin_unlock(&g_blk_lock);
    return ok;
}

bool blk_flush(void) {
    if (!g_blk.present) return false;
    if (g_blk.is_ramdisk) return true;
#if defined(__x86_64__)
    rex_spin_lock(&g_blk_lock);
    outb((uint16_t)(g_ata_base + ATA_REG_DEVSEL), (uint8_t)(0xE0U | (g_ata_slave << 4)));
    ata_delay_400ns(g_ata_ctrl);
    outb((uint16_t)(g_ata_base + ATA_REG_CMD), ATA_CMD_CACHE_FLUSH);
    bool ok = ata_wait_not_busy(g_ata_base);
    rex_spin_unlock(&g_blk_lock);
    return ok;
#else
    return true;
#endif
}
