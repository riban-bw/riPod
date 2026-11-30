/* Minimal file API. Target: FatFs (FAT32/exFAT on the microSD).
 * Simulator: POSIX, rooted at a host directory.
 * Paths are absolute ("/Music/a.ogg") and UTF-8. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct vfs_file vfs_file;
typedef struct vfs_dir  vfs_dir;

enum { VFS_READ = 0, VFS_WRITE = 1 /* create + truncate */ };

typedef struct {
    char     name[256];
    bool     is_dir;
    bool     hidden;
    uint32_t size;
} vfs_dirent;

bool      vfs_mount(void);
void      vfs_unmount(void);
vfs_file *vfs_open(const char *path, int mode);
int       vfs_read(vfs_file *f, void *buf, int len);       /* bytes or -1 */
int       vfs_write(vfs_file *f, const void *buf, int len);
bool      vfs_seek(vfs_file *f, uint32_t pos);
uint32_t  vfs_tell(vfs_file *f);
uint32_t  vfs_size(vfs_file *f);
void      vfs_close(vfs_file *f);
vfs_dir  *vfs_opendir(const char *path);
bool      vfs_readdir(vfs_dir *d, vfs_dirent *e);           /* false at end */
void      vfs_closedir(vfs_dir *d);
bool      vfs_mkdir(const char *path);
bool      vfs_remove(const char *path);
bool      vfs_rename(const char *from, const char *to);
