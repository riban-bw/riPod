/* Top-level UI-context loop shared by the firmware and the simulator. */
#include "app.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "dlna.h"
#include "fwupdate.h"
#include "gfx.h"
#include "hal.h"
#include "input.h"
#include "library.h"
#include "player.h"
#include "settings.h"
#include "ui.h"
#include "vfs.h"
#include "websync.h"

static uint32_t last_input;
static bool     backlight_on = true;
static bool     sleeping;
static bool     disk_mode, eject_latch;
static bool     mounted;
static bool     fw_wait;          /* Update Firmware: waiting for a computer */
static uint32_t fw_wait_at;
static bool     wifi_mode;        /* Wi-Fi Sync screen */
enum { FWU_ASK_NONE, FWU_ASK_INSTALL, FWU_ASK_SWITCH };
static int      fwu_ask;          /* "Install firmware?" / "Go back?" screen */
static fwu_info_t fwu_info;
static uint32_t wifi_shown;       /* what the Wi-Fi Sync screen shows */
static int      wired_vol = -1;   /* volume to restore when a headset with
                                     its own (absolute) volume goes away */

static void fwu_after_restart(void);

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
    settings.r_valid = pi.have_queue && pi.list.idx != IDX_DLNA;   /* streams: no */
    settings.r_shuffle = pi.shuffle;
    settings.r_idx = pi.list.idx;
    settings.r_start = pi.list.start;
    settings.r_count = pi.list.count;
    settings.r_qpos = pi.qpos;
    settings.r_ms = pi.pos_ms;
    settings.r_seed = pi.seed;
    settings.r_slot = pi.slot;
    settings.volume = (uint8_t)(wired_vol >= 0 ? wired_vol : player_get_volume());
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

/* WIFI_FILE, if the card has one: network name on line 1, password on
 * line 2 (any line endings; a missing line 2 means an open network). A
 * way to set up Wi-Fi from a computer; Settings > Wi-Fi does the same. */
static bool read_wifi_file(char *ssid, int sn, char *pass, int pn)
{
    char buf[160];
    vfs_file *f = vfs_open(WIFI_FILE, VFS_READ);
    if (!f) return false;
    int n = vfs_read(f, buf, sizeof buf - 1);
    vfs_close(f);
    if (n <= 0) return false;
    buf[n] = 0;
    char *l1 = buf, *l2 = "";
    char *e = strpbrk(l1, "\r\n");
    if (e) {
        *e++ = 0;
        while (*e == '\r' || *e == '\n') e++;
        l2 = e;
        if ((e = strpbrk(l2, "\r\n"))) *e = 0;
    }
    if (!l1[0] || strlen(l1) >= (size_t)sn || strlen(l2) >= (size_t)pn) return false;
    strcpy(ssid, l1);
    strcpy(pass, l2);
    return true;
}

/* Turn Wi-Fi on if the user left it on, and rejoin the saved network. A
 * wifi.txt that names another network (or password) replaces it. */
static void wifi_start_saved(void)
{
    if (!wifi_available()) return;
    char ssid[33], pass[64];
    if (read_wifi_file(ssid, sizeof ssid, pass, sizeof pass) &&
        (strcmp(ssid, settings.wifi_ssid) || strcmp(pass, settings.wifi_pass) || !settings.wifi_on)) {
        strcpy(settings.wifi_ssid, ssid);
        strcpy(settings.wifi_pass, pass);
        settings.wifi_on = settings.wifi_auto = 1;
        settings_save();
    }
    memset(pass, 0, sizeof pass);
    if (!settings.wifi_on) return;
    wifi_enable(true);
    if (settings.wifi_auto && settings.wifi_ssid[0]) wifi_join(settings.wifi_ssid, settings.wifi_pass);
}

static void bt_headset_button(bt_cmd_t c)
{
    player_info_t pi;
    player_get_info(&pi);
    switch (c) {
    case BT_CMD_PLAY:     if (pi.state != PS_PLAYING) player_toggle(); break;
    case BT_CMD_PAUSE:
    case BT_CMD_STOP:     if (pi.state == PS_PLAYING) player_toggle(); break;
    case BT_CMD_NEXT:     player_next(); break;
    case BT_CMD_PREV:     player_prev(); break;
    case BT_CMD_FFWD:     player_seek_rel(5000); break;
    case BT_CMD_REWIND:   player_seek_rel(-5000); break;
    case BT_CMD_VOL_UP:   player_set_volume(player_get_volume() + 2); ui_show_volume(); break;
    case BT_CMD_VOL_DOWN: player_set_volume(player_get_volume() - 2); ui_show_volume(); break;
    default:              break;
    }
    ui_invalidate();
}

/* Remember a newly connected headset; pause when the headset goes away, as
 * a phone does, so music doesn't suddenly come out of the wired output.
 * While connected, follow the headset's buttons (AVRCP), keep its volume
 * and the player's in step, and tell it what is playing. */
static void bt_poll(uint32_t now)
{
    static bt_state_t last;
    static bool       info_sent;
    static uint32_t   last_seq, last_status;
    static int        last_vol = -1;
    if (!bt_available()) return;
    bt_state_t s = bt_state();
    if (s != last) {
        if (s == BT_CONNECTED) {
            uint8_t a[6];
            if (bt_connected_addr(a) && memcmp(a, settings.bt_addr, 6)) {
                memcpy(settings.bt_addr, a, 6);
                settings_save();
            }
            info_sent = false;
        } else if (last == BT_CONNECTED) {
            player_info_t pi;
            player_get_info(&pi);
            if (pi.state == PS_PLAYING) player_toggle();
        }
        last = s;
        ui_invalidate();
    }

    /* With absolute volume the headset scales the audio, so the player
     * sends it at full level; the wired volume comes back afterwards. */
    bool abs_vol = s == BT_CONNECTED && bt_abs_volume();
    player_set_unity_gain(abs_vol);
    if (abs_vol && wired_vol < 0) {
        wired_vol = player_get_volume();
        last_vol = -1;
    } else if (!abs_vol && wired_vol >= 0) {
        player_set_volume(wired_vol);
        settings.volume = (uint8_t)wired_vol;
        wired_vol = -1;
    }
    if (s != BT_CONNECTED) return;

    bt_cmd_t c;
    while ((c = bt_command()) != BT_CMD_NONE) bt_headset_button(c);

    int v = bt_headset_volume();
    if (v >= 0) {
        player_set_volume(v);
        last_vol = player_get_volume();
        ui_show_volume();
    }
    v = player_get_volume();
    if (v != last_vol) {
        bt_set_volume(v);
        last_vol = v;
        if (!abs_vol) settings.volume = (uint8_t)v;
    }

    if (!info_sent || now - last_status >= 250) {
        player_info_t pi;
        player_get_info(&pi);
        if (!info_sent || pi.track_seq != last_seq)
            bt_now_playing(pi.track_seq, pi.title, pi.artist, pi.album,
                           pi.have_queue ? pi.qpos + 1 : 0, pi.qlen, pi.len_ms);
        bt_play_status(pi.state, pi.pos_ms);
        info_sent = true;
        last_seq = pi.track_seq;
        last_status = now;
    }
}

/* Keep the splash up for at least SPLASH_MS after it was drawn. */
static void splash_wait(uint32_t shown_at)
{
    uint32_t t = hal_millis() - shown_at;
    if (t < SPLASH_MS) hal_delay_ms(SPLASH_MS - t);
}

void app_init(void)
{
    lcd_init();
    gfx_clear(RGB(255, 255, 255));
    lcd_update(0, LCD_H);

    /* Woken by touching the wheel while HOLD is on: go straight back off,
     * as the original iPod does. */
    if (hal_hold_switch() && !hal_usb_present()) hal_power_off();

    mounted = vfs_mount();
    if (mounted) {
        /* Library and settings from before the renames to ribanPod and
         * then riPod. */
        vfs_dir *d = vfs_opendir(LIB_DIR);
        if (d) vfs_closedir(d);
        else if (!vfs_rename(LIB_DIR_OLD, LIB_DIR)) vfs_rename(LIB_DIR_OLDER, LIB_DIR);
    }
    ui_splash();                       /* reads the card, so after mounting */
    uint32_t splash_at = hal_millis();
    settings_load();
    lcd_backlight(settings.brightness);
    bool have_lib = mounted && lib_load();
    splash_wait(splash_at);
    fwu_after_restart();               /* early: a trial image must confirm */
    if (!mounted) {
        ui_message(FW_NAME, "No card", "Insert a FAT32/exFAT microSD card");
        return;
    }
    if (!have_lib) ui_scan_library();
    ui_init();
    restore();
    bt_start();
    wifi_start_saved();
    last_input = hal_millis();
}

static void go_to_sleep(void)
{
    app_save_resume();
    player_shutdown();
    ui_lib_close();
    if (bt_available()) bt_enable(false);
    if (wifi_available()) wifi_enable(false);
    ui_message("Sleep", "Goodbye", NULL);
    hal_delay_ms(600);
    backlight(false);
    lcd_sleep(true);
    hal_power_off();          /* on the target this sleeps and never returns */
    sleeping = true;
}

static void wake(void)
{
    sleeping = false;
    lcd_sleep(false);
    ui_splash();
    uint32_t splash_at = hal_millis();
    backlight(true);
    ui_lib_reopen();
    restore();
    bt_start();
    wifi_start_saved();
    splash_wait(splash_at);
    ui_invalidate();
}

/* Save the resume point and restart, into the USB bootloader or the
 * firmware. On the target this never returns. */
static void app_reboot(bool bootloader)
{
    fw_wait = false;
    if (mounted && !disk_mode) {
        app_save_resume();
        player_shutdown();
        ui_lib_close();
    }
    backlight(true);
    if (bootloader)
        ui_message("Firmware Update", "Copy ripod.uf2 to", "the RP2350 drive on your computer");
    else
        ui_message(FW_NAME, "Restarting", NULL);
    hal_delay_ms(800);
    hal_reboot(bootloader);
    /* Simulator only: carry on as before. */
    if (mounted && !disk_mode) {
        ui_lib_reopen();
        restore();
    }
    ui_invalidate();
}

/* Settings > Update Firmware, or MENU + SELECT held at wake-up. The
 * bootloader can't be left without a computer (only a UF2 copy or picotool
 * gets out of it), so wait for one here instead. */
void app_firmware_update(void)
{
    fw_wait = true;
    fw_wait_at = hal_millis();
    backlight(true);
    ui_message3("Firmware Update", "Connect to a computer", "Press MENU to cancel",
                "Or send ripod.uf2 with Wi-Fi Sync");
}

static void fw_wait_poll(uint32_t now)
{
    wheel_raw_t r;
    bool cancel = false;
    while (wheel_poll(&r))
        if (r.buttons & BTN_MENU) cancel = true;
    if (usb_host_connected()) { app_reboot(true); return; }
    if (cancel || now - fw_wait_at > FW_WAIT_MS) {
        fw_wait = false;
        input_reset();
        last_input = now;
        if (mounted) ui_invalidate();
        else ui_message(FW_NAME, "No card", "Insert a FAT32/exFAT microSD card");
    }
}

/* ---- Firmware update over Wi-Fi --------------------------------------
 * Wi-Fi Sync's page leaves a checked ripod.uf2 at FWU_FILE (websync.c).
 * Leaving Wi-Fi Sync asks whether to install it. Installing writes the
 * spare flash partition, checks it, and restarts into it on trial; the
 * old firmware stays until the new one has started (hal_firmware_confirm
 * at startup). FWU_MARK tells the next start what was meant to happen. */

static bool file_exists(const char *path)
{
    vfs_file *f = vfs_open(path, VFS_READ);
    if (f) vfs_close(f);
    return f != NULL;
}

static void fwu_progress(const char *phase, uint32_t done, uint32_t total)
{
    static uint32_t last;
    uint32_t t = hal_millis();
    if (t - last < 200 && done != total) return;
    last = t;
    char b[48];
    snprintf(b, sizeof b, "%lu%%", (unsigned long)(total ? (uint64_t)done * 100 / total : 0));
    ui_message3("Firmware Update", phase, b, "Don't switch the riPod off");
}

static void fwu_offer(void)
{
    const char *why;
    if (!fwu_check(FWU_FILE, &fwu_info, &why)) {
        vfs_remove(FWU_FILE);
        ui_message3("Firmware Update", "Can't install it", why, NULL);
        hal_delay_ms(3000);
        ui_invalidate();
        return;
    }
    char l1[48], l2[64];
    snprintf(l1, sizeof l1, "Install riPod %s?", fwu_info.version);
    snprintf(l2, sizeof l2, "Now running %s, which is kept.", fwu_running_version());
    ui_message3("Firmware Update", l1, l2, "SELECT installs, MENU cancels");
    fwu_ask = FWU_ASK_INSTALL;
    last_input = hal_millis();
}

/* Settings > Previous Firmware. */
void app_previous_firmware(void)
{
    const char *prev = fwu_previous();
    if (!prev) return;
    char l1[48], l2[64];
    snprintf(l1, sizeof l1, "Go back to riPod %s?", prev);
    snprintf(l2, sizeof l2, "%s is kept: you can switch again.", fwu_running_version());
    backlight(true);
    ui_message3("Previous Firmware", l1, l2, "SELECT switches, MENU cancels");
    fwu_ask = FWU_ASK_SWITCH;
    last_input = hal_millis();
}

/* Everything off before flash is written, and back on if it isn't used. */
static void fwu_quiet(void)
{
    app_save_resume();
    player_shutdown();
    ui_lib_close();
    if (bt_available()) bt_enable(false);
    if (wifi_available()) wifi_enable(false);
}

static void fwu_resume(void)
{
    ui_lib_reopen();
    restore();
    bt_start();
    wifi_start_saved();
}

/* Notes what is meant to happen, then restarts into the spare partition. */
static void fwu_restart(const char *kind, const char *version)
{
    char m[40];
    snprintf(m, sizeof m, "%s %s", kind, version);
    vfs_file *f = vfs_open(FWU_MARK, VFS_WRITE);
    if (f) { vfs_write(f, m, (int)strlen(m)); vfs_close(f); }
    ui_message3(kind[0] == 's' ? "Previous Firmware" : "Firmware Update", "Restarting",
                version, NULL);
    hal_delay_ms(800);
    fwflash_boot();                          /* the target stops here */
    /* Simulator: carry on as if restarted into the same firmware. */
    fwu_resume();
    ui_invalidate();
}

static void fwu_install_now(void)
{
    const char *why = NULL;
    if (!hal_usb_present() && hal_battery_mv() < FWU_MIN_MV) {
        why = "Charge the battery first";
    } else {
        fwu_quiet();
        if (fwu_install(FWU_FILE, &fwu_info, fwu_progress, &why)) {
            vfs_remove(FWU_FILE);
            fwu_restart("update", fwu_info.version);
            return;
        }
        fwu_refresh_previous();              /* probably gone now */
        fwu_resume();
    }
    vfs_remove(FWU_FILE);
    ui_message3("Firmware Update", "Not installed", why, "The firmware is unchanged");
    hal_delay_ms(3000);
    ui_invalidate();
}

static void fwu_switch_now(void)
{
    char v[24];
    snprintf(v, sizeof v, "%s", fwu_previous() ? fwu_previous() : "");
    fwu_quiet();
    if (v[0] && fwflash_restore()) {
        fwu_restart("switch", v);
        return;
    }
    fwu_resume();
    fwu_refresh_previous();
    ui_message3("Previous Firmware", "Can't switch", "The previous firmware can't be restored",
                "The firmware is unchanged");
    hal_delay_ms(3000);
    ui_invalidate();
}

static void fwu_poll(uint32_t now)
{
    wheel_raw_t r;
    uint8_t pressed = 0;
    while (wheel_poll(&r)) pressed |= r.buttons;
    int mode = fwu_ask;
    if (pressed & BTN_SELECT) {
        fwu_ask = FWU_ASK_NONE;
        if (mode == FWU_ASK_INSTALL) fwu_install_now();
        else fwu_switch_now();
    } else if ((pressed & BTN_MENU) || now - last_input > FWU_ASK_MS) {
        fwu_ask = FWU_ASK_NONE;
        if (mode == FWU_ASK_INSTALL) vfs_remove(FWU_FILE);
        input_reset();
        last_input = now;
        ui_invalidate();
    }
}

/* At startup: make a new firmware permanent, keep the one it replaced, and
 * say how an update or switch went. */
static void fwu_after_restart(void)
{
    bool started = hal_firmware_confirm();
    if (started) fwu_keep_previous();
    else fwu_refresh_previous();
    if (!mounted) return;
    char m[40] = "";
    vfs_file *f = vfs_open(FWU_MARK, VFS_READ);
    if (!f) return;
    int n = vfs_read(f, m, sizeof m - 1);
    vfs_close(f);
    vfs_remove(FWU_MARK);
    m[n > 0 ? n : 0] = 0;
    bool sw = !strncmp(m, "switch ", 7);
    const char *want = strchr(m, ' ') ? strchr(m, ' ') + 1 : m;
    const char *title = sw ? "Previous Firmware" : "Firmware Update";
    char l2[64], l3[64] = "";
    if (started) {
        snprintf(l2, sizeof l2, "Now running riPod %s", fwu_running_version());
        if (fwu_previous())
            snprintf(l3, sizeof l3, "%s kept: Settings > Previous Firmware", fwu_previous());
        ui_message3(title, sw ? "Switched" : "Updated", l2, l3[0] ? l3 : NULL);
    } else {
        snprintf(l2, sizeof l2, "riPod %s didn't start. Still %s.", want, fwu_running_version());
        ui_message3(title, sw ? "Not switched" : "Not updated", l2, "Your settings are unchanged");
    }
    hal_delay_ms(2500);
}

/* ---- Wi-Fi Sync ---------------------------------------------------------
 * Uses the network joined in Settings > Wi-Fi. Like Disk Mode, playback
 * stops and the library is closed while files arrive; leaving rescans the
 * library if anything was added. Wi-Fi stays on afterwards. */

void app_wifi_sync(void)
{
    app_save_resume();
    player_shutdown();
    ui_lib_close();
    wifi_mode = true;
    wifi_shown = 0xFFFFFFFFu;               /* draw at the next poll */
    backlight(true);
    if (ws_begin()) wifi_serve(true);
}

static void wifi_sync_leave(void)
{
    ws_stats_t st;
    ws_get_stats(&st);
    wifi_serve(false);                      /* closes connections first */
    wifi_task();
    ws_end();
    wifi_mode = false;
    input_reset();
    last_input = hal_millis();
    if (st.files) {                         /* new songs: index them */
        settings.r_valid = 0;
        ui_scan_library();
    }
    ui_lib_reopen();
    restore();
    if (file_exists(FWU_FILE)) fwu_offer();    /* after the rescan: the new
                                                 firmware won't redo it */
}

static void wifi_poll(uint32_t now)
{
    wheel_raw_t r;
    bool menu = false;
    while (wheel_poll(&r))
        if (r.buttons & BTN_MENU) menu = true;

    ws_stats_t st;
    ws_get_stats(&st);
    wifi_state_t ws = wifi_state();
    bool idle = ws == WIFI_READY && !st.receiving && now - st.last_activity_ms > WIFI_IDLE_MS;
    if (menu || idle) { wifi_sync_leave(); return; }

    /* Redraw only when something shown has changed. */
    uint32_t sig = (uint32_t)ws * 31u + (uint32_t)st.files * 7919u +
                   (uint32_t)st.failed * 104729u + st.receiving;
    for (const char *p = st.current; *p; p++) sig = sig * 33u + (uint8_t)*p;
    if (sig == wifi_shown) return;
    wifi_shown = sig;

    char l1[48], l2[64], l3[96];
    switch (ws) {
    case WIFI_READY: {
        char ip[20];
        wifi_address(ip, sizeof ip);
        snprintf(l1, sizeof l1, "http://%s.local", WIFI_HOSTNAME);
        snprintf(l2, sizeof l2, "or http://%s", ip);
        if (st.receiving)
            snprintf(l3, sizeof l3, "Receiving %s", st.current);
        else if (st.firmware[0])
            snprintf(l3, sizeof l3, "riPod %s received. MENU to install.", st.firmware);
        else if (st.failed)
            snprintf(l3, sizeof l3, "%d received, %d failed. MENU when done.",
                     st.files, st.failed);
        else if (st.files)
            snprintf(l3, sizeof l3, "%d received. Press MENU when done.", st.files);
        else
            snprintf(l3, sizeof l3, "Open this in a browser. MENU when done.");
        ui_message3("Wi-Fi Sync", l1, l2, l3);
        break;
    }
    case WIFI_JOINING:
        snprintf(l1, sizeof l1, "Joining %s", settings.wifi_ssid);
        ui_message3("Wi-Fi Sync", l1, "Press MENU to cancel", NULL);
        break;
    default:
        ui_message3("Wi-Fi Sync", "Not connected",
                    "Join a network in Settings > Wi-Fi", "Press MENU to go back");
        break;
    }
}

/* A new firmware copied to the RIPOD-FW drive, written and checked by
 * the target: restart into it on trial, as a Wi-Fi update does. */
static void app_new_firmware(void)
{
    char v[24] = "";
    fwu_spare_version(v, sizeof v);
    fw_wait = false;
    fwu_ask = FWU_ASK_NONE;
    backlight(true);
    if (mounted && !disk_mode) {         /* else the card is the computer's */
        fwu_quiet();
        fwu_restart("update", v);       /* the target stops here */
        return;
    }
    ui_message3("Firmware Update", "Restarting", v, NULL);
    hal_delay_ms(800);
    fwflash_boot();
    ui_invalidate();                    /* simulator */
}

/* USB, wherever the UI loop is: picotool's restarts and new firmware on
 * the RIPOD-FW drive come first, whatever is on screen. True if one was
 * handled (on the target it doesn't return). */
static bool usb_poll(void)
{
    usb_task();
    int rq = usb_reboot_request();
    if (rq == USB_REBOOT_NONE) return false;
    if (rq == USB_REBOOT_NEW_FIRMWARE) app_new_firmware();
    else app_reboot(rq == USB_REBOOT_BOOTLOADER);
    return true;
}

static void disk_mode_poll(void)
{
    if (usb_poll()) return;
    if (fw_wait) return;                            /* not disk mode */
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
    if (wifi_available()) wifi_task();
    if (fwu_ask) { if (!usb_poll()) fwu_poll(now); return; }
    if (wifi_mode) {                    /* no Disk Mode meanwhile */
        if (usb_poll()) return;
        wifi_poll(now);
        return;
    }
    disk_mode_poll();
    if (fw_wait) { fw_wait_poll(now); return; }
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
        if (fw_wait || wifi_mode || fwu_ask) return;   /* took over the screen */
    }
    if (sleeping) return;

    int timeout_s = settings_backlight_s[settings.backlight];
    if (timeout_s && backlight_on && now - last_input > (uint32_t)timeout_s * 1000)
        backlight(false);

    bt_poll(now);
    ui_tick(now);
}
