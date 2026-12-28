#pragma once

#include <rex/types.h>

#define BLK_SECTOR_SIZE 512U

typedef struct blk_info {
    bool     present;
    bool     is_ramdisk;
    uint64_t sector_count;
    char     model[41];
} blk_info_t;

/* Probe hardware ATA PIO (x86_64) or initialize FAT32-formatted RAM disk fallback */
bool blk_init(void);
bool blk_is_present(void);
void blk_get_info(blk_info_t *out);

bool blk_read(uint64_t lba, uint32_t count, void *buf);
bool blk_write(uint64_t lba, uint32_t count, const void *buf);
bool blk_flush(void);
