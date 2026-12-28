#include <rex/pci.h>

static pci_device_t g_pci_devs[PCI_MAX_DEVICES];
static size_t       g_pci_count = 0;

#if defined(__x86_64__)

static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t v;
    __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t addr = (1U << 31) |
                    ((uint32_t)bus << 16) |
                    ((uint32_t)(slot & 0x1FU) << 11) |
                    ((uint32_t)(func & 0x07U) << 8) |
                    ((uint32_t)(offset & 0xFCU));
    outl(0xCF8U, addr);
    return inl(0xCFCU);
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = (1U << 31) |
                    ((uint32_t)bus << 16) |
                    ((uint32_t)(slot & 0x1FU) << 11) |
                    ((uint32_t)(func & 0x07U) << 8) |
                    ((uint32_t)(offset & 0xFCU));
    outl(0xCF8U, addr);
    outl(0xCFCU, val);
}

void pci_enable_bus_master(const pci_device_t *dev) {
    if (!dev) return;
    uint32_t cmd = pci_read32(dev->bus, dev->slot, dev->func, 0x04U);
    cmd |= 0x07U; /* I/O space + Memory space + Bus Master */
    pci_write32(dev->bus, dev->slot, dev->func, 0x04U, cmd);
}

void pci_init(void) {
    g_pci_count = 0;
    kmemset(g_pci_devs, 0, sizeof(g_pci_devs));

    for (uint8_t slot = 0; slot < 32U && g_pci_count < PCI_MAX_DEVICES; slot++) {
        uint32_t id0 = pci_read32(0U, slot, 0U, 0x00U);
        if ((id0 & 0xFFFFU) == 0xFFFFU) continue;

        uint32_t hdr = pci_read32(0U, slot, 0U, 0x0CU);
        uint8_t max_func = (((hdr >> 16) & 0x80U) != 0U) ? 8U : 1U;

        for (uint8_t func = 0; func < max_func && g_pci_count < PCI_MAX_DEVICES; func++) {
            uint32_t id = pci_read32(0U, slot, func, 0x00U);
            uint16_t vendor = (uint16_t)(id & 0xFFFFU);
            if (vendor == 0xFFFFU) continue;

            pci_device_t *d = &g_pci_devs[g_pci_count++];
            d->bus        = 0U;
            d->slot       = slot;
            d->func       = func;
            d->vendor_id  = vendor;
            d->device_id  = (uint16_t)((id >> 16) & 0xFFFFU);

            uint32_t cls  = pci_read32(0U, slot, func, 0x08U);
            d->prog_if    = (uint8_t)((cls >> 8) & 0xFFU);
            d->subclass   = (uint8_t)((cls >> 16) & 0xFFU);
            d->class_code = (uint8_t)((cls >> 24) & 0xFFU);

            uint32_t intr = pci_read32(0U, slot, func, 0x3CU);
            d->irq_line   = (uint8_t)(intr & 0xFFU);

            for (uint8_t b = 0; b < 6U; b++) {
                d->bar[b] = pci_read32(0U, slot, func, (uint8_t)(0x10U + b * 4U));
            }
        }
    }
}

#else /* !__x86_64__ */

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    REX_UNUSED(bus); REX_UNUSED(slot); REX_UNUSED(func); REX_UNUSED(offset);
    return 0xFFFFFFFFU;
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    REX_UNUSED(bus); REX_UNUSED(slot); REX_UNUSED(func); REX_UNUSED(offset); REX_UNUSED(val);
}

void pci_enable_bus_master(const pci_device_t *dev) {
    REX_UNUSED(dev);
}

void pci_init(void) {
    g_pci_count = 0;
}

#endif

size_t pci_device_count(void) {
    return g_pci_count;
}

const pci_device_t *pci_get_device(size_t index) {
    if (index >= g_pci_count) return NULL;
    return &g_pci_devs[index];
}

const pci_device_t *pci_find_device(uint16_t vendor_id, uint16_t device_id) {
    for (size_t i = 0; i < g_pci_count; i++) {
        if (g_pci_devs[i].vendor_id == vendor_id &&
            g_pci_devs[i].device_id == device_id) {
            return &g_pci_devs[i];
        }
    }
    return NULL;
}
