#include <rex/fat32.h>
#include <rex/blk.h>
#include <rex/serial.h>
#include <rex/sync.h>

/* ============================================================================
 * Real FAT32 Filesystem Driver (8.3 + LFN Read, Full Read/Write/Mkdir/Unlink)
 * Strict-alignment safe for both x86_64 and aarch64.
 * ============================================================================ */

#define FAT32_ATTR_RO      0x01U
#define FAT32_ATTR_HIDDEN  0x02U
#define FAT32_ATTR_SYSTEM  0x04U
#define FAT32_ATTR_VOLID   0x08U
#define FAT32_ATTR_DIR     0x10U
#define FAT32_ATTR_ARCHIVE 0x20U
#define FAT32_ATTR_LFN     0x0FU

#define FAT32_EOC          0x0FFFFFF8U
#define FAT32_EOC_WRITE    0x0FFFFFFFU
#define FAT32_MASK         0x0FFFFFFFU

#define FAT32_MAX_SEC_PER_CLUS 64U

static struct {
    bool     mounted;
    bool     is_ramdisk;
    uint64_t part_lba;
    uint32_t bytes_per_sec;
    uint32_t sec_per_clus;
    uint32_t reserved_secs;
    uint32_t num_fats;
    uint32_t fat_size_secs;
    uint32_t root_cluster;
    uint32_t total_sectors;
    uint32_t total_clusters;
    uint64_t fat_start_lba;
    uint64_t data_start_lba;
    char     label[12];
} g_fs;

static rex_spinlock_t g_fat_lock;
static uint8_t        g_sec_buf[BLK_SECTOR_SIZE];
static uint8_t        g_fat_buf[BLK_SECTOR_SIZE];

static inline uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static bool str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (to_upper(*a) != to_upper(*b)) return false;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static uint64_t cluster_to_lba(uint32_t clus) {
    return g_fs.data_start_lba + (uint64_t)(clus - 2U) * (uint64_t)g_fs.sec_per_clus;
}

static uint32_t fat_get(uint32_t clus) {
    if (clus < 2U || clus >= g_fs.total_clusters + 2U) return FAT32_EOC_WRITE;
    uint32_t fat_offset = clus * 4U;
    uint32_t sec_idx    = fat_offset / BLK_SECTOR_SIZE;
    uint32_t ent_off    = fat_offset % BLK_SECTOR_SIZE;
    if (!blk_read(g_fs.fat_start_lba + sec_idx, 1U, g_fat_buf)) {
        return FAT32_EOC_WRITE;
    }
    return rd32(g_fat_buf + ent_off) & FAT32_MASK;
}

static bool fat_set(uint32_t clus, uint32_t val) {
    if (clus < 2U || clus >= g_fs.total_clusters + 2U) return false;
    uint32_t fat_offset = clus * 4U;
    uint32_t sec_idx    = fat_offset / BLK_SECTOR_SIZE;
    uint32_t ent_off    = fat_offset % BLK_SECTOR_SIZE;
    if (!blk_read(g_fs.fat_start_lba + sec_idx, 1U, g_fat_buf)) {
        return false;
    }
    uint32_t cur = rd32(g_fat_buf + ent_off);
    uint32_t nv  = (cur & 0xF0000000U) | (val & FAT32_MASK);
    wr32(g_fat_buf + ent_off, nv);
    for (uint32_t f = 0; f < g_fs.num_fats; f++) {
        uint64_t lba = g_fs.fat_start_lba + (uint64_t)f * g_fs.fat_size_secs + sec_idx;
        if (!blk_write(lba, 1U, g_fat_buf)) return false;
    }
    return true;
}

static uint32_t fat_alloc_cluster(void) {
    for (uint32_t s = 0; s < g_fs.fat_size_secs; s++) {
        if (!blk_read(g_fs.fat_start_lba + s, 1U, g_fat_buf)) return 0U;
        for (uint32_t i = 0; i < BLK_SECTOR_SIZE / 4U; i++) {
            uint32_t clus = s * (BLK_SECTOR_SIZE / 4U) + i;
            if (clus < 2U) continue;
            if (clus >= g_fs.total_clusters + 2U) return 0U;
            if ((rd32(g_fat_buf + i * 4U) & FAT32_MASK) == 0U) {
                if (!fat_set(clus, FAT32_EOC_WRITE)) return 0U;
                kmemset(g_sec_buf, 0, BLK_SECTOR_SIZE);
                uint64_t lba = cluster_to_lba(clus);
                for (uint32_t cs = 0; cs < g_fs.sec_per_clus; cs++) {
                    if (!blk_write(lba + cs, 1U, g_sec_buf)) return 0U;
                }
                return clus;
            }
        }
    }
    return 0U;
}

static void fat_free_chain(uint32_t start) {
    uint32_t cur = start;
    uint32_t guard = 0;
    while (cur >= 2U && cur < FAT32_EOC && guard < g_fs.total_clusters) {
        uint32_t next = fat_get(cur);
        fat_set(cur, 0U);
        cur = next;
        guard++;
    }
}

static void decode_83_name(const uint8_t *ent, char *out, size_t cap) {
    size_t pos = 0;
    int name_end = 7;
    while (name_end >= 0 && ent[name_end] == ' ') name_end--;
    for (int i = 0; i <= name_end && pos + 1 < cap; i++) {
        out[pos++] = (char)ent[i];
    }
    int ext_end = 10;
    while (ext_end >= 8 && ent[ext_end] == ' ') ext_end--;
    if (ext_end >= 8 && pos + 1 < cap) {
        out[pos++] = '.';
        for (int i = 8; i <= ext_end && pos + 1 < cap; i++) {
            out[pos++] = (char)ent[i];
        }
    }
    out[pos] = '\0';
}

static bool encode_83_name(const char *name, uint8_t out[11]) {
    if (!name || name[0] == '\0') return false;
    kmemset(out, ' ', 11);

    const char *dot = NULL;
    for (const char *p = name; *p; p++) {
        if (*p == '.') dot = p;
    }

    size_t base_len = dot ? (size_t)(dot - name) : kstrlen(name);
    if (base_len == 0) return false;
    if (base_len > 8) base_len = 8;
    for (size_t i = 0; i < base_len; i++) {
        char c = to_upper(name[i]);
        if (c == '/' || c == '\\' || c == ' ') c = '_';
        out[i] = (uint8_t)c;
    }

    if (dot && dot[1] != '\0') {
        size_t ext_len = kstrlen(dot + 1);
        if (ext_len > 3) ext_len = 3;
        for (size_t i = 0; i < ext_len; i++) {
            char c = to_upper(dot[1 + i]);
            if (c == '/' || c == '\\' || c == ' ') c = '_';
            out[8 + i] = (uint8_t)c;
        }
    }
    return true;
}

typedef struct fat32_entry_loc {
    uint32_t first_cluster;
    uint32_t size;
    uint8_t  attr;
    uint64_t dir_lba;
    uint32_t dir_off;
    char     name[VFS_MAX_NAME];
} fat32_entry_loc_t;

static void lfn_collect_part(const uint8_t *ent, char *lfn_buf) {
    uint8_t ord = ent[0] & 0x3FU;
    if (ord == 0 || ord > 4) return;
    size_t base = (size_t)(ord - 1U) * 13U;
    static const uint8_t offs[13] = {
        1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30
    };
    for (size_t i = 0; i < 13; i++) {
        uint16_t ch = rd16(ent + offs[i]);
        if (base + i >= VFS_MAX_NAME - 1) break;
        if (ch == 0x0000U || ch == 0xFFFFU) {
            lfn_buf[base + i] = '\0';
            break;
        }
        lfn_buf[base + i] = (ch < 128U) ? (char)ch : '?';
    }
}

static bool dir_find_child(uint32_t dir_clus, const char *target_name, fat32_entry_loc_t *out) {
    uint32_t cur = dir_clus;
    uint32_t guard = 0;
    char lfn_buf[VFS_MAX_NAME];
    bool has_lfn = false;
    kmemset(lfn_buf, 0, sizeof(lfn_buf));

    while (cur >= 2U && cur < FAT32_EOC && guard < g_fs.total_clusters) {
        uint64_t base_lba = cluster_to_lba(cur);
        for (uint32_t s = 0; s < g_fs.sec_per_clus; s++) {
            if (!blk_read(base_lba + s, 1U, g_sec_buf)) return false;
            for (uint32_t off = 0; off < BLK_SECTOR_SIZE; off += 32U) {
                const uint8_t *e = g_sec_buf + off;
                if (e[0] == 0x00U) return false;
                if (e[0] == 0xE5U) {
                    has_lfn = false;
                    kmemset(lfn_buf, 0, sizeof(lfn_buf));
                    continue;
                }
                uint8_t attr = e[11];
                if (attr == FAT32_ATTR_LFN) {
                    if (e[0] & 0x40U) kmemset(lfn_buf, 0, sizeof(lfn_buf));
                    lfn_collect_part(e, lfn_buf);
                    has_lfn = true;
                    continue;
                }
                if (attr & FAT32_ATTR_VOLID) {
                    has_lfn = false;
                    continue;
                }

                char short_name[VFS_MAX_NAME];
                decode_83_name(e, short_name, sizeof(short_name));
                const char *cand = (has_lfn && lfn_buf[0] != '\0') ? lfn_buf : short_name;

                if (str_eq_ci(cand, target_name) || str_eq_ci(short_name, target_name)) {
                    if (out) {
                        out->first_cluster = ((uint32_t)rd16(e + 20) << 16) | (uint32_t)rd16(e + 26);
                        out->size          = rd32(e + 28);
                        out->attr          = attr;
                        out->dir_lba       = base_lba + s;
                        out->dir_off       = off;
                        kstrncpy(out->name, cand, VFS_MAX_NAME - 1);
                        out->name[VFS_MAX_NAME - 1] = '\0';
                    }
                    return true;
                }
                has_lfn = false;
                kmemset(lfn_buf, 0, sizeof(lfn_buf));
            }
        }
        cur = fat_get(cur);
        guard++;
    }
    return false;
}

static bool resolve_path(const char *rel_path, fat32_entry_loc_t *out, bool *is_root) {
    if (!g_fs.mounted || !rel_path) return false;
    const char *p = rel_path;
    while (*p == '/') p++;
    if (*p == '\0') {
        if (is_root) *is_root = true;
        if (out) {
            kmemset(out, 0, sizeof(*out));
            out->first_cluster = g_fs.root_cluster;
            out->attr = FAT32_ATTR_DIR;
            kstrcpy(out->name, "/");
        }
        return true;
    }

    if (is_root) *is_root = false;
    uint32_t cur_dir = g_fs.root_cluster;
    fat32_entry_loc_t loc;
    kmemset(&loc, 0, sizeof(loc));

    while (*p != '\0') {
        const char *seg = p;
        while (*p != '\0' && *p != '/') p++;
        size_t len = (size_t)(p - seg);
        while (*p == '/') p++;

        if (len == 0 || (len == 1 && seg[0] == '.')) continue;
        if (len >= VFS_MAX_NAME) return false;

        char part[VFS_MAX_NAME];
        kmemcpy(part, seg, len);
        part[len] = '\0';

        if (!dir_find_child(cur_dir, part, &loc)) return false;
        if (*p != '\0') {
            if ((loc.attr & FAT32_ATTR_DIR) == 0) return false;
            cur_dir = (loc.first_cluster >= 2U) ? loc.first_cluster : g_fs.root_cluster;
        }
    }

    if (out) *out = loc;
    return true;
}

static bool split_parent_dir(const char *rel_path, uint32_t *out_parent_clus, char *out_name, size_t cap) {
    if (!rel_path) return false;
    size_t len = kstrlen(rel_path);
    while (len > 1 && rel_path[len - 1] == '/') len--;
    if (len == 0 || (len == 1 && rel_path[0] == '/')) return false;

    size_t slash = len;
    while (slash > 0 && rel_path[slash - 1] != '/') slash--;
    size_t base_len = len - slash;
    if (base_len == 0 || base_len >= cap) return false;
    kmemcpy(out_name, rel_path + slash, base_len);
    out_name[base_len] = '\0';

    if (slash <= 1) {
        *out_parent_clus = g_fs.root_cluster;
        return true;
    }

    char parent_path[VFS_MAX_PATH];
    if (slash >= sizeof(parent_path)) return false;
    kmemcpy(parent_path, rel_path, slash);
    parent_path[slash] = '\0';

    fat32_entry_loc_t ploc;
    bool is_root = false;
    if (!resolve_path(parent_path, &ploc, &is_root)) return false;
    if ((ploc.attr & FAT32_ATTR_DIR) == 0) return false;
    *out_parent_clus = is_root ? g_fs.root_cluster : ploc.first_cluster;
    return (*out_parent_clus >= 2U);
}

static bool dir_create_entry(uint32_t dir_clus, const char *name, uint8_t attr,
                             uint32_t first_clus, uint32_t size, fat32_entry_loc_t *out) {
    uint8_t short_name[11];
    if (!encode_83_name(name, short_name)) return false;

    uint32_t cur = dir_clus;
    uint32_t last = dir_clus;
    uint32_t guard = 0;

    while (cur >= 2U && cur < FAT32_EOC && guard < g_fs.total_clusters) {
        uint64_t base_lba = cluster_to_lba(cur);
        for (uint32_t s = 0; s < g_fs.sec_per_clus; s++) {
            if (!blk_read(base_lba + s, 1U, g_sec_buf)) return false;
            for (uint32_t off = 0; off < BLK_SECTOR_SIZE; off += 32U) {
                uint8_t *e = g_sec_buf + off;
                if (e[0] == 0x00U || e[0] == 0xE5U) {
                    kmemset(e, 0, 32U);
                    kmemcpy(e, short_name, 11U);
                    e[11] = attr;
                    wr16(e + 20, (uint16_t)(first_clus >> 16));
                    wr16(e + 26, (uint16_t)(first_clus & 0xFFFFU));
                    wr32(e + 28, size);
                    if (!blk_write(base_lba + s, 1U, g_sec_buf)) return false;
                    if (out) {
                        out->first_cluster = first_clus;
                        out->size          = size;
                        out->attr          = attr;
                        out->dir_lba       = base_lba + s;
                        out->dir_off       = off;
                        decode_83_name(e, out->name, sizeof(out->name));
                    }
                    return true;
                }
            }
        }
        last = cur;
        cur = fat_get(cur);
        guard++;
    }

    uint32_t new_clus = fat_alloc_cluster();
    if (new_clus < 2U) return false;
    if (!fat_set(last, new_clus)) return false;

    kmemset(g_sec_buf, 0, BLK_SECTOR_SIZE);
    kmemcpy(g_sec_buf, short_name, 11U);
    g_sec_buf[11] = attr;
    wr16(g_sec_buf + 20, (uint16_t)(first_clus >> 16));
    wr16(g_sec_buf + 26, (uint16_t)(first_clus & 0xFFFFU));
    wr32(g_sec_buf + 28, size);
    uint64_t lba = cluster_to_lba(new_clus);
    if (!blk_write(lba, 1U, g_sec_buf)) return false;
    if (out) {
        out->first_cluster = first_clus;
        out->size          = size;
        out->attr          = attr;
        out->dir_lba       = lba;
        out->dir_off       = 0U;
        decode_83_name(g_sec_buf, out->name, sizeof(out->name));
    }
    return true;
}

static bool parse_bpb_at(uint64_t part_lba) {
    if (!blk_read(part_lba, 1U, g_sec_buf)) return false;
    if (g_sec_buf[510] != 0x55U || g_sec_buf[511] != 0xAAU) return false;

    uint16_t bps = rd16(g_sec_buf + 11);
    uint8_t  spc = g_sec_buf[13];
    uint16_t rsv = rd16(g_sec_buf + 14);
    uint8_t  nf  = g_sec_buf[16];
    uint32_t fsz = rd32(g_sec_buf + 36);
    uint32_t tot = rd32(g_sec_buf + 32);
    uint32_t rc  = rd32(g_sec_buf + 44);

    if (bps != BLK_SECTOR_SIZE || spc == 0 || spc > FAT32_MAX_SEC_PER_CLUS ||
        rsv == 0 || nf == 0 || fsz == 0 || tot == 0 || rc < 2U) {
        return false;
    }

    uint32_t data_secs = tot - (rsv + nf * fsz);
    uint32_t clusters  = data_secs / spc;
    if (clusters == 0) return false;

    g_fs.mounted        = true;
    g_fs.part_lba       = part_lba;
    g_fs.bytes_per_sec  = bps;
    g_fs.sec_per_clus   = spc;
    g_fs.reserved_secs  = rsv;
    g_fs.num_fats       = nf;
    g_fs.fat_size_secs  = fsz;
    g_fs.root_cluster   = rc;
    g_fs.total_sectors  = tot;
    g_fs.total_clusters = clusters;
    g_fs.fat_start_lba  = part_lba + rsv;
    g_fs.data_start_lba = part_lba + rsv + (uint64_t)nf * fsz;

    kmemcpy(g_fs.label, g_sec_buf + 71, 11);
    g_fs.label[11] = '\0';
    for (int i = 10; i >= 0 && g_fs.label[i] == ' '; i--) g_fs.label[i] = '\0';
    if (g_fs.label[0] == '\0') kstrcpy(g_fs.label, "REXOSDISK");

    blk_info_t bi;
    blk_get_info(&bi);
    g_fs.is_ramdisk = bi.is_ramdisk;
    return true;
}

bool fat32_mount(void) {
    rex_spin_init(&g_fat_lock);
    kmemset(&g_fs, 0, sizeof(g_fs));

    if (!blk_is_present()) return false;

    if (parse_bpb_at(0ULL)) {
        return true;
    }

    uint8_t mbr[BLK_SECTOR_SIZE];
    if (!blk_read(0ULL, 1U, mbr)) return false;
    if (mbr[510] == 0x55U && mbr[511] == 0xAAU) {
        for (int i = 0; i < 4; i++) {
            const uint8_t *pe = mbr + 446 + i * 16;
            uint8_t ptype = pe[4];
            uint32_t plba = rd32(pe + 8);
            if ((ptype == 0x0BU || ptype == 0x0CU) && plba > 0U) {
                if (parse_bpb_at(plba)) return true;
            }
        }
    }
    return false;
}

bool fat32_is_mounted(void) {
    return g_fs.mounted;
}

void fat32_get_info(fat32_info_t *out) {
    if (!out) return;
    kmemset(out, 0, sizeof(*out));
    out->mounted             = g_fs.mounted;
    out->is_ramdisk          = g_fs.is_ramdisk;
    out->bytes_per_sector    = g_fs.bytes_per_sec;
    out->sectors_per_cluster = g_fs.sec_per_clus;
    out->total_clusters      = g_fs.total_clusters;
    out->root_cluster        = g_fs.root_cluster;
    out->volume_bytes        = (uint64_t)g_fs.total_sectors * (uint64_t)g_fs.bytes_per_sec;
    kstrncpy(out->label, g_fs.label, sizeof(out->label) - 1);
}

int fat32_readdir(const char *rel_path, vfs_dirent_t *out, size_t max_entries) {
    if (!g_fs.mounted || !rel_path || !out) return -1;
    rex_spin_lock(&g_fat_lock);

    fat32_entry_loc_t loc;
    bool is_root = false;
    if (!resolve_path(rel_path, &loc, &is_root) || (loc.attr & FAT32_ATTR_DIR) == 0) {
        rex_spin_unlock(&g_fat_lock);
        return -1;
    }

    uint32_t cur = is_root ? g_fs.root_cluster : loc.first_cluster;
    int count = 0;
    uint32_t guard = 0;
    char lfn_buf[VFS_MAX_NAME];
    bool has_lfn = false;
    kmemset(lfn_buf, 0, sizeof(lfn_buf));

    while (cur >= 2U && cur < FAT32_EOC && (size_t)count < max_entries && guard < g_fs.total_clusters) {
        uint64_t base_lba = cluster_to_lba(cur);
        for (uint32_t s = 0; s < g_fs.sec_per_clus && (size_t)count < max_entries; s++) {
            if (!blk_read(base_lba + s, 1U, g_sec_buf)) {
                rex_spin_unlock(&g_fat_lock);
                return count;
            }
            for (uint32_t off = 0; off < BLK_SECTOR_SIZE && (size_t)count < max_entries; off += 32U) {
                const uint8_t *e = g_sec_buf + off;
                if (e[0] == 0x00U) {
                    rex_spin_unlock(&g_fat_lock);
                    return count;
                }
                if (e[0] == 0xE5U) {
                    has_lfn = false;
                    kmemset(lfn_buf, 0, sizeof(lfn_buf));
                    continue;
                }
                uint8_t attr = e[11];
                if (attr == FAT32_ATTR_LFN) {
                    if (e[0] & 0x40U) kmemset(lfn_buf, 0, sizeof(lfn_buf));
                    lfn_collect_part(e, lfn_buf);
                    has_lfn = true;
                    continue;
                }
                if (attr & FAT32_ATTR_VOLID) {
                    has_lfn = false;
                    continue;
                }

                char short_name[VFS_MAX_NAME];
                decode_83_name(e, short_name, sizeof(short_name));
                const char *name = (has_lfn && lfn_buf[0] != '\0') ? lfn_buf : short_name;
                has_lfn = false;
                kmemset(lfn_buf, 0, sizeof(lfn_buf));

                if (kstrcmp(name, ".") == 0 || kstrcmp(name, "..") == 0) continue;

                kstrncpy(out[count].name, name, VFS_MAX_NAME - 1);
                out[count].name[VFS_MAX_NAME - 1] = '\0';
                out[count].type = (attr & FAT32_ATTR_DIR) ? VFS_DIR : VFS_FILE;
                out[count].size = (attr & FAT32_ATTR_DIR) ? 0U : rd32(e + 28);
                count++;
            }
        }
        cur = fat_get(cur);
        guard++;
    }

    rex_spin_unlock(&g_fat_lock);
    return count;
}

bool fat32_stat(const char *rel_path, vfs_stat_info_t *out) {
    if (!g_fs.mounted || !rel_path || !out) return false;
    rex_spin_lock(&g_fat_lock);

    fat32_entry_loc_t loc;
    bool is_root = false;
    if (!resolve_path(rel_path, &loc, &is_root)) {
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    out->id          = loc.first_cluster + 1000U;
    out->type        = (loc.attr & FAT32_ATTR_DIR) ? VFS_DIR : VFS_FILE;
    out->size        = (loc.attr & FAT32_ATTR_DIR) ? 0U : loc.size;
    out->child_count = 0;
    rex_spin_unlock(&g_fat_lock);
    return true;
}

ssize_t fat32_read(const char *rel_path, void *buf, size_t len, size_t offset) {
    if (!g_fs.mounted || !rel_path || !buf) return -1;
    rex_spin_lock(&g_fat_lock);

    fat32_entry_loc_t loc;
    bool is_root = false;
    if (!resolve_path(rel_path, &loc, &is_root) || (loc.attr & FAT32_ATTR_DIR) != 0) {
        rex_spin_unlock(&g_fat_lock);
        return -1;
    }

    if (offset >= loc.size || loc.first_cluster < 2U) {
        rex_spin_unlock(&g_fat_lock);
        return 0;
    }

    size_t to_read = loc.size - offset;
    if (to_read > len) to_read = len;

    uint32_t clus_bytes = g_fs.sec_per_clus * BLK_SECTOR_SIZE;
    uint32_t skip_clus  = (uint32_t)(offset / clus_bytes);
    size_t   in_clus    = offset % clus_bytes;

    uint32_t cur = loc.first_cluster;
    for (uint32_t i = 0; i < skip_clus && cur >= 2U && cur < FAT32_EOC; i++) {
        cur = fat_get(cur);
    }

    uint8_t *dst = (uint8_t *)buf;
    size_t done = 0;
    while (done < to_read && cur >= 2U && cur < FAT32_EOC) {
        uint64_t base_lba = cluster_to_lba(cur);
        uint32_t sec_idx  = (uint32_t)(in_clus / BLK_SECTOR_SIZE);
        size_t   sec_off  = in_clus % BLK_SECTOR_SIZE;

        for (; sec_idx < g_fs.sec_per_clus && done < to_read; sec_idx++) {
            if (!blk_read(base_lba + sec_idx, 1U, g_sec_buf)) {
                rex_spin_unlock(&g_fat_lock);
                return (done > 0) ? (ssize_t)done : -1;
            }
            size_t chunk = BLK_SECTOR_SIZE - sec_off;
            if (chunk > to_read - done) chunk = to_read - done;
            kmemcpy(dst + done, g_sec_buf + sec_off, chunk);
            done += chunk;
            sec_off = 0;
        }
        in_clus = 0;
        cur = fat_get(cur);
    }

    rex_spin_unlock(&g_fat_lock);
    return (ssize_t)done;
}

ssize_t fat32_write(const char *rel_path, const void *buf, size_t len) {
    if (!g_fs.mounted || !rel_path || (!buf && len > 0)) return -1;
    rex_spin_lock(&g_fat_lock);

    fat32_entry_loc_t loc;
    bool is_root = false;
    bool exists  = resolve_path(rel_path, &loc, &is_root);
    if (exists) {
        if ((loc.attr & FAT32_ATTR_DIR) != 0) {
            rex_spin_unlock(&g_fat_lock);
            return -1;
        }
        if (loc.first_cluster >= 2U) {
            fat_free_chain(loc.first_cluster);
        }
    } else {
        uint32_t parent_clus = 0;
        char fname[VFS_MAX_NAME];
        if (!split_parent_dir(rel_path, &parent_clus, fname, sizeof(fname))) {
            rex_spin_unlock(&g_fat_lock);
            return -1;
        }
        if (!dir_create_entry(parent_clus, fname, FAT32_ATTR_ARCHIVE, 0U, 0U, &loc)) {
            rex_spin_unlock(&g_fat_lock);
            return -1;
        }
    }

    uint32_t first_clus = 0U;
    uint32_t prev_clus  = 0U;
    size_t   done       = 0;
    const uint8_t *src  = (const uint8_t *)buf;

    while (done < len) {
        uint32_t clus = fat_alloc_cluster();
        if (clus < 2U) {
            if (first_clus >= 2U) fat_free_chain(first_clus);
            rex_spin_unlock(&g_fat_lock);
            return -1;
        }
        if (first_clus == 0U) first_clus = clus;
        if (prev_clus >= 2U)  fat_set(prev_clus, clus);
        prev_clus = clus;

        uint64_t base_lba = cluster_to_lba(clus);
        for (uint32_t s = 0; s < g_fs.sec_per_clus && done < len; s++) {
            kmemset(g_sec_buf, 0, BLK_SECTOR_SIZE);
            size_t chunk = len - done;
            if (chunk > BLK_SECTOR_SIZE) chunk = BLK_SECTOR_SIZE;
            kmemcpy(g_sec_buf, src + done, chunk);
            if (!blk_write(base_lba + s, 1U, g_sec_buf)) {
                rex_spin_unlock(&g_fat_lock);
                return -1;
            }
            done += chunk;
        }
    }

    if (!blk_read(loc.dir_lba, 1U, g_sec_buf)) {
        rex_spin_unlock(&g_fat_lock);
        return -1;
    }
    uint8_t *e = g_sec_buf + loc.dir_off;
    wr16(e + 20, (uint16_t)(first_clus >> 16));
    wr16(e + 26, (uint16_t)(first_clus & 0xFFFFU));
    wr32(e + 28, (uint32_t)len);
    if (!blk_write(loc.dir_lba, 1U, g_sec_buf)) {
        rex_spin_unlock(&g_fat_lock);
        return -1;
    }

    blk_flush();
    rex_spin_unlock(&g_fat_lock);
    return (ssize_t)len;
}

bool fat32_mkdir(const char *rel_path) {
    if (!g_fs.mounted || !rel_path) return false;
    rex_spin_lock(&g_fat_lock);

    fat32_entry_loc_t existing;
    bool is_root = false;
    if (resolve_path(rel_path, &existing, &is_root)) {
        bool ok = (existing.attr & FAT32_ATTR_DIR) != 0;
        rex_spin_unlock(&g_fat_lock);
        return ok;
    }

    uint32_t parent_clus = 0;
    char dname[VFS_MAX_NAME];
    if (!split_parent_dir(rel_path, &parent_clus, dname, sizeof(dname))) {
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    uint32_t new_clus = fat_alloc_cluster();
    if (new_clus < 2U) {
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    kmemset(g_sec_buf, 0, BLK_SECTOR_SIZE);
    kmemset(g_sec_buf, ' ', 11);
    g_sec_buf[0]  = '.';
    g_sec_buf[11] = FAT32_ATTR_DIR;
    wr16(g_sec_buf + 20, (uint16_t)(new_clus >> 16));
    wr16(g_sec_buf + 26, (uint16_t)(new_clus & 0xFFFFU));

    uint32_t dotdot_clus = (parent_clus == g_fs.root_cluster) ? 0U : parent_clus;
    kmemset(g_sec_buf + 32, ' ', 11);
    g_sec_buf[32] = '.';
    g_sec_buf[33] = '.';
    g_sec_buf[43] = FAT32_ATTR_DIR;
    wr16(g_sec_buf + 52, (uint16_t)(dotdot_clus >> 16));
    wr16(g_sec_buf + 58, (uint16_t)(dotdot_clus & 0xFFFFU));

    if (!blk_write(cluster_to_lba(new_clus), 1U, g_sec_buf)) {
        fat_free_chain(new_clus);
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    if (!dir_create_entry(parent_clus, dname, FAT32_ATTR_DIR, new_clus, 0U, NULL)) {
        fat_free_chain(new_clus);
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    blk_flush();
    rex_spin_unlock(&g_fat_lock);
    return true;
}

bool fat32_unlink(const char *rel_path) {
    if (!g_fs.mounted || !rel_path) return false;
    rex_spin_lock(&g_fat_lock);

    fat32_entry_loc_t loc;
    bool is_root = false;
    if (!resolve_path(rel_path, &loc, &is_root) || is_root) {
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    if ((loc.attr & FAT32_ATTR_DIR) != 0 && loc.first_cluster >= 2U) {
        uint64_t base_lba = cluster_to_lba(loc.first_cluster);
        if (blk_read(base_lba, 1U, g_sec_buf)) {
            for (uint32_t off = 0; off < BLK_SECTOR_SIZE; off += 32U) {
                const uint8_t *e = g_sec_buf + off;
                if (e[0] == 0x00U) break;
                if (e[0] == 0xE5U || e[11] == FAT32_ATTR_LFN) continue;
                char sn[VFS_MAX_NAME];
                decode_83_name(e, sn, sizeof(sn));
                if (kstrcmp(sn, ".") != 0 && kstrcmp(sn, "..") != 0) {
                    rex_spin_unlock(&g_fat_lock);
                    return false;
                }
            }
        }
    }

    if (loc.first_cluster >= 2U) {
        fat_free_chain(loc.first_cluster);
    }

    if (!blk_read(loc.dir_lba, 1U, g_sec_buf)) {
        rex_spin_unlock(&g_fat_lock);
        return false;
    }
    g_sec_buf[loc.dir_off] = 0xE5U;
    if (!blk_write(loc.dir_lba, 1U, g_sec_buf)) {
        rex_spin_unlock(&g_fat_lock);
        return false;
    }

    blk_flush();
    rex_spin_unlock(&g_fat_lock);
    return true;
}
