#include <rex/acpi.h>
#include <rex/serial.h>

static rex_smp_info_t g_smp;

#if defined(__x86_64__)

static inline uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void cpuid_query(uint32_t leaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(0));
    if (eax) *eax = a;
    if (ebx) *ebx = b;
    if (ecx) *ecx = c;
    if (edx) *edx = d;
}

static void read_cpuid_strings(void) {
    uint32_t a, b, c, d;
    cpuid_query(0U, &a, &b, &c, &d);
    kmemcpy(g_smp.vendor + 0, &b, 4);
    kmemcpy(g_smp.vendor + 4, &d, 4);
    kmemcpy(g_smp.vendor + 8, &c, 4);
    g_smp.vendor[12] = '\0';

    cpuid_query(1U, &a, &b, &c, &d);
    g_smp.bsp_apic_id = (uint8_t)((b >> 24) & 0xFFU);

    uint32_t max_ext = 0;
    cpuid_query(0x80000000U, &max_ext, &b, &c, &d);
    if (max_ext >= 0x80000004U) {
        uint32_t brand_regs[12];
        for (uint32_t i = 0; i < 3U; i++) {
            cpuid_query(0x80000002U + i,
                        &brand_regs[i * 4 + 0], &brand_regs[i * 4 + 1],
                        &brand_regs[i * 4 + 2], &brand_regs[i * 4 + 3]);
        }
        kmemcpy(g_smp.brand, brand_regs, 48);
        g_smp.brand[48] = '\0';
    } else {
        kstrcpy(g_smp.brand, "x86_64 Processor");
    }
}

static bool acpi_checksum_ok(const uint8_t *p, size_t len) {
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++) sum = (uint8_t)(sum + p[i]);
    return (sum == 0U);
}

static const uint8_t *scan_rsdp_range(uintptr_t start, uintptr_t end) {
    for (uintptr_t addr = start; addr + 20U <= end; addr += 16U) {
        const uint8_t *p = (const uint8_t *)addr;
        if (kmemcmp(p, "RSD PTR ", 8) == 0 && acpi_checksum_ok(p, 20U)) {
            return p;
        }
    }
    return NULL;
}

static void parse_madt(const uint8_t *madt) {
    uint32_t len = rd32(madt + 4);
    if (len < 44U || !acpi_checksum_ok(madt, len)) return;

    g_smp.madt_found = true;
    g_smp.lapic_phys = rd32(madt + 36);
    g_smp.cpu_count  = 0;

    uint32_t off = 44U;
    while (off + 2U <= len) {
        uint8_t etype = madt[off + 0];
        uint8_t elen  = madt[off + 1];
        if (elen < 2U || off + elen > len) break;

        if (etype == 0U && elen >= 8U && g_smp.cpu_count < REX_MAX_CPUS) {
            uint8_t acpi_id = madt[off + 2];
            uint8_t apic_id = madt[off + 3];
            uint32_t flags  = rd32(madt + off + 4);
            if ((flags & 3U) != 0U) {
                rex_cpu_info_t *ci = &g_smp.cpus[g_smp.cpu_count++];
                ci->acpi_id = acpi_id;
                ci->apic_id = apic_id;
                ci->enabled = true;
                ci->is_bsp  = (apic_id == g_smp.bsp_apic_id);
            }
        } else if (etype == 9U && elen >= 16U && g_smp.cpu_count < REX_MAX_CPUS) {
            uint32_t x2id   = rd32(madt + off + 4);
            uint32_t flags  = rd32(madt + off + 8);
            uint32_t acpi_u = rd32(madt + off + 12);
            if ((flags & 3U) != 0U) {
                rex_cpu_info_t *ci = &g_smp.cpus[g_smp.cpu_count++];
                ci->acpi_id = (uint8_t)(acpi_u & 0xFFU);
                ci->apic_id = (uint8_t)(x2id & 0xFFU);
                ci->enabled = true;
                ci->is_bsp  = (ci->apic_id == g_smp.bsp_apic_id);
            }
        }
        off += elen;
    }
}

void acpi_init(void) {
    kmemset(&g_smp, 0, sizeof(g_smp));
    read_cpuid_strings();

    /* Check EBDA first, then BIOS ROM 0xE0000..0xFFFFF */
    uint16_t ebda_seg = rd16((const uint8_t *)(uintptr_t)0x040EULL);
    uintptr_t ebda_base = (uintptr_t)ebda_seg << 4;
    const uint8_t *rsdp = NULL;
    if (ebda_base >= 0x80000ULL && ebda_base < 0xA0000ULL) {
        rsdp = scan_rsdp_range(ebda_base, ebda_base + 1024U);
    }
    if (!rsdp) {
        rsdp = scan_rsdp_range(0x000E0000ULL, 0x00100000ULL);
    }

    if (rsdp) {
        g_smp.acpi_found = true;
        uint8_t rev = rsdp[15];
        uint32_t rsdt_phys = rd32(rsdp + 16);
        uint64_t xsdt_phys = (rev >= 2U) ? rd64(rsdp + 24) : 0ULL;

        if (xsdt_phys != 0ULL && xsdt_phys < 0x100000000ULL) {
            const uint8_t *xsdt = (const uint8_t *)(uintptr_t)xsdt_phys;
            uint32_t xlen = rd32(xsdt + 4);
            if (xlen >= 36U && kmemcmp(xsdt, "XSDT", 4) == 0 && acpi_checksum_ok(xsdt, xlen)) {
                uint32_t entries = (xlen - 36U) / 8U;
                for (uint32_t i = 0; i < entries; i++) {
                    uint64_t taddr = rd64(xsdt + 36U + i * 8U);
                    if (taddr != 0ULL && taddr < 0x100000000ULL) {
                        const uint8_t *tbl = (const uint8_t *)(uintptr_t)taddr;
                        if (kmemcmp(tbl, "APIC", 4) == 0) {
                            parse_madt(tbl);
                            break;
                        }
                    }
                }
            }
        }

        if (!g_smp.madt_found && rsdt_phys != 0U) {
            const uint8_t *rsdt = (const uint8_t *)(uintptr_t)rsdt_phys;
            uint32_t rlen = rd32(rsdt + 4);
            if (rlen >= 36U && kmemcmp(rsdt, "RSDT", 4) == 0 && acpi_checksum_ok(rsdt, rlen)) {
                uint32_t entries = (rlen - 36U) / 4U;
                for (uint32_t i = 0; i < entries; i++) {
                    uint32_t taddr = rd32(rsdt + 36U + i * 4U);
                    if (taddr != 0U) {
                        const uint8_t *tbl = (const uint8_t *)(uintptr_t)taddr;
                        if (kmemcmp(tbl, "APIC", 4) == 0) {
                            parse_madt(tbl);
                            break;
                        }
                    }
                }
            }
        }
    }

    if (g_smp.cpu_count == 0) {
        g_smp.cpu_count = 1U;
        g_smp.cpus[0].acpi_id = 0U;
        g_smp.cpus[0].apic_id = g_smp.bsp_apic_id;
        g_smp.cpus[0].enabled = true;
        g_smp.cpus[0].is_bsp  = true;
    }
}

#else /* !__x86_64__ (aarch64) */

void acpi_init(void) {
    kmemset(&g_smp, 0, sizeof(g_smp));
    kstrcpy(g_smp.vendor, "ARM");
    kstrcpy(g_smp.brand, "Cortex-A72 (AArch64 EL1)");
    g_smp.cpu_count = 1U;
    g_smp.cpus[0].acpi_id = 0U;
    g_smp.cpus[0].apic_id = 0U;
    g_smp.cpus[0].enabled = true;
    g_smp.cpus[0].is_bsp  = true;
}

#endif

uint32_t acpi_cpu_count(void) {
    return (g_smp.cpu_count > 0U) ? g_smp.cpu_count : 1U;
}

void acpi_get_smp_info(rex_smp_info_t *out) {
    if (!out) return;
    *out = g_smp;
}
