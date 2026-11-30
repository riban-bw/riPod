/* vfs.h on top of FatFs (FAT32 / exFAT, UTF-8 long file names). FatFs is
 * built with FF_FS_REENTRANT so both cores may use it concurrently, each
 * through its own file handles. */
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#include "vfs.h"

struct vfs_file { FIL fil; };
struct vfs_dir  { DIR dir; };

static FATFS fs;

bool vfs_mount(void)   { return f_mount(&fs, "", 1) == FR_OK; }
void vfs_unmount(void) { f_mount(NULL, "", 0); }

vfs_file *vfs_open(const char *path, int mode)
{
    vfs_file *f = malloc(sizeof *f);
    if (!f) return NULL;
    BYTE m = mode == VFS_WRITE ? (FA_READ | FA_WRITE | FA_CREATE_ALWAYS) : FA_READ;
    if (f_open(&f->fil, path, m) != FR_OK) { free(f); return NULL; }
    return f;
}

int vfs_read(vfs_file *f, void *buf, int len)
{
    UINT br;
    return f_read(&f->fil, buf, (UINT)len, &br) == FR_OK ? (int)br : -1;
}

int vfs_write(vfs_file *f, const void *buf, int len)
{
    UINT bw;
    return f_write(&f->fil, buf, (UINT)len, &bw) == FR_OK ? (int)bw : -1;
}

bool     vfs_seek(vfs_file *f, uint32_t pos) { return f_lseek(&f->fil, pos) == FR_OK && f_tell(&f->fil) == pos; }
uint32_t vfs_tell(vfs_file *f)               { return (uint32_t)f_tell(&f->fil); }
uint32_t vfs_size(vfs_file *f)               { return (uint32_t)f_size(&f->fil); }
void     vfs_close(vfs_file *f)              { f_close(&f->fil); free(f); }

vfs_dir *vfs_opendir(const char *path)
{
    vfs_dir *d = malloc(sizeof *d);
    if (!d) return NULL;
    if (f_opendir(&d->dir, path) != FR_OK) { free(d); return NULL; }
    return d;
}

bool vfs_readdir(vfs_dir *d, vfs_dirent *e)
{
    FILINFO fi;
    if (f_readdir(&d->dir, &fi) != FR_OK || !fi.fname[0]) return false;
    strncpy(e->name, fi.fname, sizeof e->name - 1);
    e->name[sizeof e->name - 1] = 0;
    e->is_dir = (fi.fattrib & AM_DIR) != 0;
    e->hidden = (fi.fattrib & (AM_HID | AM_SYS)) != 0;
    e->size   = (uint32_t)fi.fsize;
    return true;
}

void vfs_closedir(vfs_dir *d) { f_closedir(&d->dir); free(d); }

bool vfs_mkdir(const char *path)
{
    FRESULT r = f_mkdir(path);
    return r == FR_OK || r == FR_EXIST;
}
bool vfs_remove(const char *path)            { return f_unlink(path) == FR_OK; }
bool vfs_rename(const char *a, const char *b) { return f_rename(a, b) == FR_OK; }
