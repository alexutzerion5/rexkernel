#pragma once

#include <rex/types.h>

#define REX_MAX_CPUS 64

typedef struct rex_cpu_info {
    uint8_t  acpi_id;
    uint8_t  apic_id;
    bool     enabled;
    bool     is_bsp;
} rex_cpu_info_t;

typedef struct rex_smp_info {
    bool           acpi_found;
    bool           madt_found;
    uint32_t       lapic_phys;
    uint32_t       cpu_count;
    uint8_t        bsp_apic_id;
    char           vendor[16];
    char           brand[64];
    rex_cpu_info_t cpus[REX_MAX_CPUS];
} rex_smp_info_t;

void     acpi_init(void);
uint32_t acpi_cpu_count(void);
void     acpi_get_smp_info(rex_smp_info_t *out);
