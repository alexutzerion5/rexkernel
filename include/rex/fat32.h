#pragma once

#include <rex/types.h>
#include <rex/vfs.h>

typedef struct fat32_info {
    bool     mounted;
    bool     is_ramdisk;
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t total_clusters;
    uint32_t root_cluster;
    uint64_t volume_bytes;
    char     label[12];
} fat32_info_t;

bool    fat32_mount(void);
bool    fat32_is_mounted(void);
void    fat32_get_info(fat32_info_t *out);

/* Paths passed here are relative to the mount root (e.g., "/" or "/README.TXT" or "/SUB/A.TXT") */
int     fat32_readdir(const char *rel_path, vfs_dirent_t *out, size_t max_entries);
bool    fat32_stat(const char *rel_path, vfs_stat_info_t *out);
ssize_t fat32_read(const char *rel_path, void *buf, size_t len, size_t offset);
ssize_t fat32_write(const char *rel_path, const void *buf, size_t len);
bool    fat32_mkdir(const char *rel_path);
bool    fat32_unlink(const char *rel_path);
