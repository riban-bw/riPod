/* Top-level UI-context loop shared by the firmware and the simulator. */
#include "app.h"
#include <stddef.h>
#include <string.h>
#include "config.h"
#include "gfx.h"
#include "hal.h"
#include "input.h"
#include "library.h"
#include "player.h"
#include "settings.h"
#include "ui.h"

static uint32_t last_input;
static bool     backlight_on = true;
static bool     sleeping;
static bool     disk_mode, eject_latch;
static bool     mounted;

static void backlight(bool on)
{
    if (on == backlight_on) return;
    backlight_on = on;
    lcd_backlight(on ? settings.brightness : 0);
}

void app_save_resume(void)
{
    player_info_t pi;
    player_get_info(&pi);
    settings.r_valid = pi.have_queue;
    settings.r_shuffle = pi.shuffle;
    settings.r_idx = pi.list.idx;
    settings.r_start = pi.list.start;
    settings.r_count = pi.list.count;
    settings.r_qpos = pi.qpos;
    settings.r_ms = pi.pos_ms;
    settings.r_seed = pi.seed;
    settings.r_slot = pi.slot;
    settings.volume = (uint8_t)player_get_volume();
    settings_save();
}

static void restore(void)
{
    player_set_volume(settings.volume);
    player_set_repeat((repeat_t)settings.repeat);
    if (settings.r_valid && lib_valid() &&
        settings.r_start + settings.r_count <= lib_track_count()) {
        tracklist_t l = { settings.r_idx, settings.r_start, settings.r_count };
        player_resume(&l, settings.r_qpos, settings.r_ms, settings.r_shuffle,
                      settings.r_seed, settings.r_slot);
    }
}

/* Turn the radio on if the user left it on, and reconnect the last headset. */
static void bt_start(void)
{
    static const uint8_t none[6];
    if (!bt_available() || !settings.bt_on) return;
    bt_enable(true);
    if (memcmp(settings.bt_addr, none, 6)) bt_connect(settings.bt_addr);
}

/* Remember a newly connected headset; pause when the headset goes away, as
 * a phone does, so music doesn't suddenly come out of the wired output. */
static void bt_poll(void)
{
    static bt_state_t last;
    if (!bt_available()) return;
    bt_state_t s = bt_state();
    if (s == last) return;
    if (s == BT_CONNECTED) {
        uint8_t a[6];
        if (bt_connected_addr(a) && memcmp(a, settings.bt_addr, 6)) {
            memcpy(settings.bt_addr, a, 6);
            settings_save();
        }
    } else if (last == BT_CONNECTED) {
        player_info_t pi;
        player_get_info(&pi);
        if (pi.state == PS_PLAYING) player_toggle();
    }
    last = s;
    ui_invalidate();
}

void app_init(void)
{
    lcd_init();
    gfx_clear(RGB(255, 255, 255));
    lcd_update(0, LCD_H);
    lcd_backlight(80);

    /* Woken by touching the wheel while HOLD is on: go straight back off,
     * as the original iPod does. */
    if (hal_hold_switch() && !hal_usb_present()) hal_power_off();

    mounted = vfs_mount();
    settings_load();
    lcd_backlight(settings.brightness);
    if (LCD_GRAY) lcd_contrast(settings.brightness);
    if (!mounted) {
        ui_message(FW_NAME, "No card", "Insert a FAT32/exFAT microSD card");
        return;
    }
    if (!lib_load()) ui_scan_library();
    ui_init();
    restore();
    bt_start();
    last_input = hal_millis();
}

static void go_to_sleep(void)
{
    app_save_resume();
    player_shutdown();
    ui_lib_close();
    if (bt_available()) bt_enable(false);
    ui_message("Sleep", "Goodbye", NULL);
    hal_delay_ms(600);
    backlight(false);
    lcd_sleep(true);
    hal_power_off();          /* returns only while USB power keeps us on */
    sleeping = true;
}

static void wake(void)
{
    sleeping = false;
    lcd_sleep(false);
    backlight(true);
    ui_lib_reopen();
    restore();
    bt_start();
    ui_invalidate();
}

static void disk_mode_poll(void)
{
    usb_task();
    bool host = usb_host_connected();
    if (!host) eject_latch = false;
    if (!disk_mode && host && !eject_latch) {
        app_save_resume();
        player_shutdown();
        ui_lib_close();
        vfs_unmount();
        usb_disk_enable(true);
        disk_mode = true;
        backlight(true);
        ui_message("Disk Mode", "Do not disconnect.", "Eject before disconnecting");
    } else if (disk_mode && (!host || usb_disk_ejected())) {
        if (host) eject_latch = true;
        usb_disk_enable(false);
        disk_mode = false;
        mounted = vfs_mount();
        if (!mounted) return;
        settings_load();
        if (usb_disk_written() || !lib_load()) {
            settings.r_valid = 0;
            ui_scan_library();
        }
        ui_lib_reopen();
        restore();
    }
}

void app_tick(void)
{
    uint32_t now = hal_millis();
    disk_mode_poll();
    if (disk_mode || !mounted) {
        wheel_raw_t r;
        while (wheel_poll(&r)) {}
        if (!mounted && !disk_mode && (mounted = vfs_mount())) {
            settings_load();
            if (!lib_load()) ui_scan_library();
            ui_init();
        }
        return;
    }

    static bool last_hold;
    bool hold = hal_hold_switch();
    if (hold != last_hold) {                 /* redraw the lock icon */
        last_hold = hold;
        ui_invalidate();
        if (!hold) input_reset();
    }
    wheel_raw_t r;
    while (wheel_poll(&r)) {
        if (hold) continue;
        input_feed(&r, now);
    }
    input_tick(now);

    event_t e;
    while (input_get(&e)) {
        last_input = now;
        if (sleeping) {
            if (e.type == EV_PRESS) { wake(); input_reset(); }
            continue;
        }
        if (!backlight_on) backlight(true);
        if (e.btn == BTN_PLAY && e.type == EV_REPEAT && e.held_ms >= SLEEP_HOLD_MS) {
            go_to_sleep();
            input_reset();
            return;
        }
        if (e.btn == BTN_MENU && e.type == EV_HOLD) {      /* iPod: toggle light */
            backlight(!backlight_on);
            continue;
        }
        ui_event(&e);
    }
    if (sleeping) return;

    int timeout_s = settings_backlight_s[settings.backlight];
    if (timeout_s && backlight_on && now - last_input > (uint32_t)timeout_s * 1000)
        backlight(false);

    bt_poll();
    ui_tick(now);
}
