/* Build an exFAT (or FAT32) disk image from a host directory using the
 * same FatFs build as the firmware:
 *     mkimage <image> <size_MB> <src_dir> [fat32]
 * The image can be written to a microSD card with dd, or used by the
 * FatFs-backed simulator (make fatsim). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#define DIR FF_DIR               /* FatFs and POSIX both define DIR */
#include "ff.h"
#undef DIR
#include <dirent.h>

extern const char *image_path;

static int copy_tree(const char *src, const char *dst)
{
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *e;
    int n = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sp[1024], dp[1024];
        struct stat st;
        snprintf(sp, sizeof sp, "%s/%s", src, e->d_name);
        snprintf(dp, sizeof dp, "%s/%s", dst, e->d_name);
        if (stat(sp, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (f_mkdir(dp) != FR_OK) { fprintf(stderr, "mkdir %s failed\n", dp); continue; }
            n += copy_tree(sp, dp);
        } else {
            FILE *in = fopen(sp, "rb");
            FIL out;
            if (!in || f_open(&out, dp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
                fprintf(stderr, "copy %s failed\n", dp);
                if (in) fclose(in);
                continue;
            }
            char buf[16384];
            size_t r;
            UINT w;
            while ((r = fread(buf, 1, sizeof buf, in)) > 0) f_write(&out, buf, (UINT)r, &w);
            f_close(&out);
            fclose(in);
            n++;
        }
    }
    closedir(d);
    return n;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: %s <image> <size_MB> <src_dir> [fat32]\n", argv[0]); return 2; }
    image_path = argv[1];
    FILE *f = fopen(image_path, "wb");
    if (!f) { perror(image_path); return 1; }
    fseek(f, atol(argv[2]) * 1024L * 1024L - 1, SEEK_SET);
    fputc(0, f);
    fclose(f);

    static BYTE work[FF_MAX_SS * 64];
    MKFS_PARM opt = { (argc > 4 && !strcmp(argv[4], "fat32")) ? FM_FAT32 : FM_EXFAT, 0, 0, 0, 0 };
    FRESULT r = f_mkfs("", &opt, work, sizeof work);
    if (r != FR_OK) { fprintf(stderr, "f_mkfs failed: %d\n", r); return 1; }
    FATFS fs;
    if (f_mount(&fs, "", 1) != FR_OK) { fprintf(stderr, "mount failed\n"); return 1; }
    int n = copy_tree(argv[3], "");
    f_mount(NULL, "", 0);
    printf("%s: %s, %d files\n", image_path, opt.fmt == FM_EXFAT ? "exFAT" : "FAT32", n);
    return 0;
}
