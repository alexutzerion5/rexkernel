#pragma once

#include <rex/types.h>

#define VFS_MAX_NODES     128
#define VFS_MAX_NAME      48
#define VFS_MAX_PATH      256
#define VFS_MAX_FILE_DATA 4096

typedef enum vfs_node_type {
    VFS_UNUSED = 0,
    VFS_DIR    = 1,
    VFS_FILE   = 2,
    VFS_PROC   = 3,
} vfs_node_type_t;

typedef ssize_t (*vfs_proc_read_fn)(char *buf, size_t cap);

typedef struct vfs_node {
    uint32_t         id;
    vfs_node_type_t  type;
    char             name[VFS_MAX_NAME];
    struct vfs_node *parent;
    struct vfs_node *first_child;
    struct vfs_node *next_sibling;
    char            *data;       /* regular file buffer (allocated via PMM frame when needed) */
    size_t           size;
    size_t           capacity;
    vfs_proc_read_fn proc_read;  /* dynamic generator for VFS_PROC */
} vfs_node_t;

typedef struct vfs_stat_info {
    uint32_t        id;
    vfs_node_type_t type;
    size_t          size;
    size_t          child_count;
} vfs_stat_info_t;

typedef struct vfs_dirent {
    char            name[VFS_MAX_NAME];
    vfs_node_type_t type;
    size_t          size;
} vfs_dirent_t;

void        vfs_init(void);
vfs_node_t *vfs_resolve(const char *path);
vfs_node_t *vfs_mkdir(const char *path);
vfs_node_t *vfs_create(const char *path);
ssize_t     vfs_read(const char *path, void *buf, size_t len, size_t offset);
ssize_t     vfs_write(const char *path, const void *buf, size_t len);
bool        vfs_unlink(const char *path);
int         vfs_readdir(const char *path, vfs_dirent_t *out, size_t max_entries);
bool        vfs_stat(const char *path, vfs_stat_info_t *out);
