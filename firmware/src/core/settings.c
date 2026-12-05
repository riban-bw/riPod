#include "settings.h"
#include <string.h>
#include "config.h"
#include "vfs.h"

#define SETTINGS_MAGIC 0x53504D49u   /* "IMPS" */
#define SETTINGS_PATH  LIB_DIR "/settings.bin"

settings_t settings;
const uint8_t settings_backlight_s[SETTINGS_BACKLIGHT_N] = { 0, 2, 5, 10, 20, 60 };

static void defaults(void)
{
    memset(&settings, 0, sizeof settings);
    settings.magic = SETTINGS_MAGIC;
    settings.volume = 20;
    settings.backlight = 3;
    settings.brightness = 80;
    settings.clicker = 1;
}

void settings_load(void)
{
    vfs_file *f = vfs_open(SETTINGS_PATH, VFS_READ);
    settings_t s;
    memset(&s, 0, sizeof s);              /* fields an older file lacks: 0 */
    int n = f ? vfs_read(f, &s, sizeof s) : -1;
    if (n >= (int)SETTINGS_V1_SIZE && s.magic == SETTINGS_MAGIC)
        settings = s;
    else
        defaults();
    if (f) vfs_close(f);
    if (settings.backlight >= SETTINGS_BACKLIGHT_N) settings.backlight = 3;
    if (settings.volume > VOLUME_STEPS) settings.volume = VOLUME_STEPS;
    if (settings.brightness < 10 || settings.brightness > 100) settings.brightness = 80;
    settings.wifi_ssid[sizeof settings.wifi_ssid - 1] = 0;
    settings.wifi_pass[sizeof settings.wifi_pass - 1] = 0;
}

bool settings_save(void)
{
    vfs_mkdir(LIB_DIR);
    vfs_file *f = vfs_open(SETTINGS_PATH, VFS_WRITE);
    if (!f) return false;
    bool ok = vfs_write(f, &settings, sizeof settings) == sizeof settings;
    vfs_close(f);
    return ok;
}
