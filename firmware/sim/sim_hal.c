/* Simulator HAL: virtual clock, POSIX files rooted at a host directory,
 * scripted click-wheel input, audio written to a WAV file, screenshots as
 * PPM. Single-threaded: the "audio core" runs inside sim_step(). */
#include "sim.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/core/config.h"
#include "../src/core/gfx.h"
#include "../src/core/hal.h"
#include "../src/core/player.h"
#include "../src/core/vfs.h"

static uint32_t vclock;
const char *sim_root = ".";

/* ---------------- time ---------------- */
uint32_t hal_millis(void) { return vclock; }
void (*sim_delay_hook)(uint32_t ms);
void hal_delay_ms(uint32_t ms) { if (sim_delay_hook) sim_delay_hook(ms); vclock += ms; }
void hal_dmb(void) {}
void hal_player_yield(void) { player_task(); }

/* ---------------- display ---------------- */
static int  backlight_pct = 80;
static bool lcd_asleep;
void (*sim_lcd_hook)(void);
static void lcd_changed(void) { if (sim_lcd_hook) sim_lcd_hook(); }
void lcd_init(void) {}
void lcd_update(int y0, int y1) { (void)y0; (void)y1; lcd_changed(); }
void lcd_backlight(int p) { backlight_pct = p; lcd_changed(); }
void lcd_sleep(bool s) { lcd_asleep = s; lcd_changed(); }

void sim_fb_rgb(uint8_t *rgb, bool show_sleep)
{
    for (int y = 0; y < LCD_H; y++)
        for (int x = 0; x < LCD_W; x++) {
            color_t c = gfx_fb[y][x];
            uint8_t r = (uint8_t)((c >> 11) << 3 | (c >> 13));
            uint8_t g = (uint8_t)(((c >> 5) & 63) << 2 | ((c >> 9) & 3));
            uint8_t b = (uint8_t)((c & 31) << 3 | ((c >> 2) & 7));
            if (!backlight_pct) { r /= 4; g /= 4; b /= 4; }
            if (show_sleep && lcd_asleep) r = g = b = 0;
            *rgb++ = r; *rgb++ = g; *rgb++ = b;
        }
}

void sim_screenshot(const char *path)
{
    static uint8_t rgb[LCD_W * LCD_H * 3];
    FILE *f = fopen(path, "wb");
    if (!f) return;
    sim_fb_rgb(rgb, false);
    fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
    fwrite(rgb, 1, sizeof rgb, f);
    fclose(f);
}

/* ---------------- input ---------------- */
#define WQ 256
static wheel_raw_t wq[WQ];
static uint32_t    wq_at[WQ];
static int         wq_h, wq_t;
static bool        hold_sw;

void sim_wheel_push(uint32_t at, uint8_t buttons, bool touched, uint8_t pos)
{
    wq[wq_h] = (wheel_raw_t){ buttons, touched, pos };
    wq_at[wq_h] = at;
    wq_h = (wq_h + 1) % WQ;
}

bool wheel_poll(wheel_raw_t *out)
{
    if (wq_t == wq_h || wq_at[wq_t] > vclock) return false;
    *out = wq[wq_t];
    wq_t = (wq_t + 1) % WQ;
    return true;
}
bool sim_wheel_idle(void) { return wq_t == wq_h; }
void sim_set_hold(bool on) { hold_sw = on; }
bool hal_hold_switch(void) { return hold_sw; }
void hal_click(void) {}

/* ---------------- power ---------------- */
int  hal_battery_mv(void) { return 3920; }
int  hal_battery_pct(void) { return -1; }    /* unknown: UI uses the voltage */
bool hal_charging(void) { return false; }
bool hal_usb_present(void) { return false; }
void hal_power_off(void) { printf("[sim] power off requested\n"); }
void hal_reboot(bool bootloader)
{
    printf("[sim] reboot%s\n", bootloader ? " to the USB bootloader" : "");
}
void hal_audio_amp(bool on) { (void)on; }

/* ---------------- USB ---------------- */
static bool usb_host;
static int  usb_request;
void sim_set_usb_host(bool on) { usb_host = on; }
void sim_usb_reboot_request(int r) { usb_request = r; }
bool usb_host_connected(void) { return usb_host; }
int  usb_reboot_request(void) { int r = usb_request; usb_request = USB_REBOOT_NONE; return r; }
void usb_disk_enable(bool on) { (void)on; }
bool usb_disk_ejected(void) { return false; }
bool usb_disk_written(void) { return false; }
void usb_task(void) {}

/* ---------------- Wi-Fi (simulated radio) ----------------
 * A scan takes 2 s and finds three networks. "Home Network" takes the
 * password "abba1234", "Neighbour" takes "letmein1", "Cafe Free" is open;
 * any other password is refused. Joining takes 1 s. Scripts play the
 * browser for Wi-Fi Sync (sim_main.c: get, upload), calling websync
 * directly, so wifi_task() has nothing to do.
 *
 * net_* use real sockets, so DLNA can be tested against a local server
 * (fake_dlna.py). SSDP's multicast is sent instead to the address in the
 * SIM_SSDP environment variable ("127.0.0.1:19000"). */
static const struct { const char *ssid, *pass; int rssi; } sim_nets[] = {
    { "Home Network", "abba1234", -48 },
    { "Cafe Free", "", -67 },
    { "Neighbour", "letmein1", -80 },
};
static wifi_state_t wifi_st = WIFI_OFF;
static uint32_t     wifi_ready_at, scan_done_at;
static bool         scanned;
bool wifi_available(void) { return true; }
void wifi_enable(bool on)
{
    if (on == (wifi_st != WIFI_OFF)) return;
    printf("[sim] wifi: %s\n", on ? "on" : "off");
    wifi_st = on ? WIFI_IDLE : WIFI_OFF;
    scanned = false;
    scan_done_at = 0;
}
void wifi_scan(void)
{
    if (wifi_st == WIFI_OFF || wifi_scanning()) return;
    scanned = false;
    scan_done_at = hal_millis() + 2000;
}
bool wifi_scanning(void)
{
    if (scan_done_at && hal_millis() >= scan_done_at) { scan_done_at = 0; scanned = true; }
    return scan_done_at != 0;
}
int wifi_network_count(void)
{
    wifi_scanning();
    return wifi_st != WIFI_OFF && scanned ? (int)(sizeof sim_nets / sizeof sim_nets[0]) : 0;
}
bool wifi_network(int i, char *ssid, int n, int *rssi, bool *secure)
{
    if (i < 0 || i >= wifi_network_count()) return false;
    snprintf(ssid, (size_t)n, "%s", sim_nets[i].ssid);
    if (rssi) *rssi = sim_nets[i].rssi;
    if (secure) *secure = sim_nets[i].pass[0] != 0;
    return true;
}
void wifi_join(const char *ssid, const char *pass)
{
    if (wifi_st == WIFI_OFF) return;
    printf("[sim] wifi: joining %s\n", ssid);
    wifi_ready_at = hal_millis() + 1000;
    wifi_st = WIFI_NO_NET;
    for (size_t i = 0; i < sizeof sim_nets / sizeof sim_nets[0]; i++)
        if (!strcmp(ssid, sim_nets[i].ssid))
            wifi_st = strcmp(pass, sim_nets[i].pass) ? WIFI_BAD_PASS : WIFI_JOINING;
}
void wifi_leave(void)
{
    if (wifi_st == WIFI_OFF || wifi_st == WIFI_IDLE) return;
    printf("[sim] wifi: left the network\n");
    wifi_st = WIFI_IDLE;
}
wifi_state_t wifi_state(void)
{
    if (wifi_st == WIFI_JOINING && hal_millis() >= wifi_ready_at) wifi_st = WIFI_READY;
    return wifi_st;
}
void wifi_address(char *buf, int n)
{
    snprintf(buf, (size_t)n, "%s", wifi_state() == WIFI_READY ? "192.168.1.50" : "");
}
void wifi_serve(bool on) { printf("[sim] wifi: web server %s\n", on ? "on" : "off"); }
void wifi_task(void) {}

struct net_conn { int fd; };

net_conn *net_connect(const char *host, uint16_t port, int rx_buffer)
{
    (void)rx_buffer;
    if (wifi_state() != WIFI_READY) return NULL;
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *ai;
    char ps[8];
    snprintf(ps, sizeof ps, "%u", port);
    if (getaddrinfo(host, ps, &hints, &ai)) return NULL;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, ai->ai_addr, ai->ai_addrlen)) {
        freeaddrinfo(ai);
        if (fd >= 0) close(fd);
        return NULL;
    }
    freeaddrinfo(ai);
    net_conn *c = malloc(sizeof *c);
    c->fd = fd;
    return c;
}

bool net_write(net_conn *c, const void *data, int len)
{
    const char *d = data;
    while (len > 0) {
        ssize_t r = send(c->fd, d, (size_t)len, MSG_NOSIGNAL);
        if (r <= 0) return false;
        d += r;
        len -= (int)r;
    }
    return true;
}

int net_read(net_conn *c, void *buf, int len, uint32_t timeout_ms)
{
    struct pollfd p = { .fd = c->fd, .events = POLLIN };
    if (poll(&p, 1, (int)timeout_ms) <= 0) return -1;
    ssize_t r = recv(c->fd, buf, (size_t)len, 0);
    return r < 0 ? -1 : (int)r;
}

void net_close(net_conn *c)
{
    if (!c) return;
    close(c->fd);
    free(c);
}

void net_ssdp(const char *msg, uint32_t ms,
              void (*found)(const char *reply, int len, void *arg), void *arg)
{
    const char *target = getenv("SIM_SSDP");
    char host[64];
    unsigned port;
    if (wifi_state() != WIFI_READY || !target || sscanf(target, "%63[^:]:%u", host, &port) != 2) return;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    inet_pton(AF_INET, host, &to.sin_addr);
    sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&to, sizeof to);
    printf("[sim] ssdp: M-SEARCH to %s\n", target);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long left = (long)ms - ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
        if (left <= 0) break;
        struct pollfd p = { .fd = fd, .events = POLLIN };   /* quiet for 0.4 s: done */
        if (poll(&p, 1, left < 400 ? (int)left : 400) <= 0) break;
        char b[1024];
        ssize_t r = recv(fd, b, sizeof b - 1, 0);
        if (r <= 0) break;
        b[r] = 0;
        found(b, (int)r, arg);
    }
    close(fd);
    hal_delay_ms(ms);                   /* the device would have waited */
}

/* ---------------- Firmware flash (simulated A/B partitions) ----------------
 * Two 4 MB partitions, which one runs, and the stash of a retired image's
 * first sector, as on the target (src/target/fwflash.c). With SIM_FLASH
 * set they live in that file, so separate runs act as restarts:
 * fwflash_boot() records a pending switch, and the next run starts from the
 * other partition (unless SIM_TRIAL_FAIL is set: the new image "never
 * started", so the bootrom goes back), and hal_firmware_confirm() reports
 * the update. Without SIM_FLASH it is all in memory. SIM_NO_PT=1 acts as a
 * board without a partition table. fwflash_boot() prints the CRC-32 of the
 * image (trailing 0xFF trimmed) for run_tests.sh. */
#define SIM_PART (4u << 20)
#define SIM_SEC  FWFLASH_SECTOR
typedef struct {
    uint32_t running, pending, update_boot;
    uint32_t stash_ok, stash_part, stash_crc1;
    char     stash_version[24];
    uint8_t  stash[SIM_SEC];
} sim_flash_hdr_t;
static sim_flash_hdr_t fh;
static uint8_t *fparts;               /* 2 x SIM_PART */
static bool fl_loaded;

static void fl_save(void)
{
    const char *path = getenv("SIM_FLASH");
    if (!path) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(fparts, 2 * SIM_PART, 1, f);
    fclose(f);
}

static void fl_load(void)
{
    if (fl_loaded) return;
    fl_loaded = true;
    fparts = malloc(2 * SIM_PART);
    memset(fparts, 0xFF, 2 * SIM_PART);
    memset(&fh, 0, sizeof fh);
    const char *path = getenv("SIM_FLASH");
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (f) {
        if (fread(&fh, sizeof fh, 1, f) != 1 || fread(fparts, 2 * SIM_PART, 1, f) != 1)
            memset(&fh, 0, sizeof fh);
        fclose(f);
    }
    fh.update_boot = 0;
    if (fh.pending) {                 /* this run is the restart */
        if (!getenv("SIM_TRIAL_FAIL")) { fh.running ^= 1; fh.update_boot = 1; }
        fh.pending = 0;
        printf("[sim] firmware: started from partition %c%s\n", "AB"[fh.running],
               fh.update_boot ? " (flash update boot)" : " (the new image didn't start)");
        fl_save();
    }
}

static uint8_t *spare(void) { return fparts + (fh.running ^ 1) * SIM_PART; }

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); }
    return ~c;
}

static bool erased(const uint8_t *p)
{
    for (int i = 0; i < SIM_SEC; i++) if (p[i] != 0xFF) return false;
    return true;
}

uint32_t fwflash_capacity(void)
{
    if (getenv("SIM_NO_PT")) return 0;
    fl_load();
    return SIM_PART;
}
bool fwflash_write(uint32_t offset, const uint8_t *sector)
{
    if (!fparts || offset % SIM_SEC || offset + SIM_SEC > SIM_PART) return false;
    if (offset == 0) fh.stash_ok = 0;
    memcpy(spare() + offset, sector, SIM_SEC);
    return true;
}
bool fwflash_read(uint32_t offset, void *buf, int len)
{
    if (!fparts || len < 0 || offset + (uint32_t)len > SIM_PART) return false;
    memcpy(buf, spare() + offset, (size_t)len);
    return true;
}
bool fwflash_retire(const char *version)
{
    if (!fparts || erased(spare())) return false;
    memcpy(fh.stash, spare(), SIM_SEC);
    fh.stash_part = fh.running ^ 1;
    fh.stash_crc1 = crc32(spare() + SIM_SEC, SIM_SEC);
    snprintf(fh.stash_version, sizeof fh.stash_version, "%s", version);
    fh.stash_ok = 1;
    memset(spare(), 0xFF, SIM_SEC);
    fl_save();
    printf("[sim] firmware: previous image %s retired\n", version[0] ? version : "(unknown)");
    return true;
}
bool fwflash_previous(char *version, int n)
{
    if (!fparts || !fh.stash_ok || fh.stash_part != (fh.running ^ 1) || !erased(spare()) ||
        crc32(spare() + SIM_SEC, SIM_SEC) != fh.stash_crc1)
        return false;
    snprintf(version, (size_t)n, "%s", fh.stash_version);
    return true;
}
bool fwflash_restore(void)
{
    char v[24];
    if (!fwflash_previous(v, sizeof v)) return false;
    memcpy(spare(), fh.stash, SIM_SEC);
    printf("[sim] firmware: previous image %s restored\n", v);
    return true;
}
void fwflash_boot(void)
{
    uint32_t n = SIM_PART;
    while (n && spare()[n - 1] == 0xFF) n--;
    printf("[sim] firmware: restart into partition %c, %u bytes, crc32 %08x\n",
           "AB"[fh.running ^ 1], n, crc32(spare(), n));
    fh.pending = 1;
    fl_save();
    fh.pending = 0;                   /* this process carries on as before */
}
bool hal_firmware_confirm(void)
{
    if (getenv("SIM_NO_PT")) return false;
    fl_load();
    return fh.update_boot != 0;
}

/* ---------------- Bluetooth (simulated headsets) ----------------
 * Scanning finds two fake devices after 2 s; connecting takes 1 s. Audio
 * still goes to the WAV file. Lets scripts exercise the Bluetooth menu.
 * "Sim Headphones" has AVRCP absolute volume (starting at 64/127); "Sim
 * Speaker" doesn't. sim_bt_button() and sim_bt_volume() act as the
 * headset's controls; what the player sends back is printed. */
static const struct { const char *name; uint8_t addr[6]; } bt_fake[] = {
    { "Sim Headphones", { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 } },
    { "Sim Speaker",    { 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB } },
};
static bool       bt_on, bt_found_any;
static bt_state_t bt_st = BT_OFF;
static int        bt_cur = -1;
static uint32_t   bt_scan_until, bt_conn_at;
static int        bt_hs_abs = -1, bt_hs_report = -1, bt_np_state = -1;
static uint8_t    bt_cmdq[16], bt_cq_head, bt_cq_tail;

static bool bt_has_abs(void) { return bt_st == BT_CONNECTED && bt_cur == 0; }

static void bt_update(void)
{
    if (bt_scan_until && vclock >= bt_scan_until) { bt_scan_until = 0; bt_found_any = true; }
    if (bt_st == BT_CONNECTING && vclock >= bt_conn_at) {
        bt_st = BT_CONNECTED;
        printf("[sim] bluetooth connected: %s\n", bt_fake[bt_cur].name);
        bt_hs_abs = bt_hs_report = -1;
        bt_np_state = -1;
        if (bt_has_abs()) { bt_hs_abs = 64; bt_hs_report = (64 * VOLUME_STEPS + 63) / 127; }
    }
}

bool bt_available(void) { return true; }
void bt_enable(bool on)
{
    bt_on = on;
    bt_st = on ? BT_IDLE : BT_OFF;
    bt_cur = -1;
    bt_scan_until = 0;
}
bt_state_t bt_state(void)   { bt_update(); return bt_st; }
bool bt_scanning(void)      { bt_update(); return bt_scan_until != 0; }
void bt_scan(void)          { if (bt_on) bt_scan_until = vclock + 2000; }
int  bt_device_count(void)  { bt_update(); return bt_found_any || bt_cur >= 0 ? 2 : 0; }
bool bt_device(int i, char *name, int n, uint8_t addr[6])
{
    if (i < 0 || i >= bt_device_count()) return false;
    snprintf(name, (size_t)n, "%s", bt_fake[i].name);
    memcpy(addr, bt_fake[i].addr, 6);
    return true;
}
void bt_connect(const uint8_t addr[6])
{
    if (!bt_on) return;
    for (int i = 0; i < 2; i++)
        if (!memcmp(addr, bt_fake[i].addr, 6)) { bt_cur = i; bt_st = BT_CONNECTING; bt_conn_at = vclock + 1000; }
}
void bt_disconnect(void)
{
    bt_hs_abs = -1;
    if (bt_cur >= 0) printf("[sim] bluetooth disconnected\n");
    bt_cur = -1;
    if (bt_on) bt_st = BT_IDLE;
}
bool bt_connected_addr(uint8_t addr[6])
{
    if (bt_cur < 0) return false;
    memcpy(addr, bt_fake[bt_cur].addr, 6);
    return true;
}

bt_cmd_t bt_command(void)
{
    if (bt_cq_tail == bt_cq_head) return BT_CMD_NONE;
    bt_cmd_t c = (bt_cmd_t)bt_cmdq[bt_cq_tail];
    bt_cq_tail = (uint8_t)((bt_cq_tail + 1) % sizeof bt_cmdq);
    return c;
}
bool bt_abs_volume(void) { bt_update(); return bt_has_abs(); }
void bt_set_volume(int v)
{
    int a = v * 127 / VOLUME_STEPS;
    if (!bt_has_abs() || a == bt_hs_abs) return;
    bt_hs_abs = a;
    printf("[sim] headset volume set to %d/127\n", a);
}
int bt_headset_volume(void) { int v = bt_hs_report; bt_hs_report = -1; return v; }
void bt_now_playing(uint32_t seq, const char *title, const char *artist, const char *album,
                    uint32_t n, uint32_t total, uint32_t len_ms)
{
    (void)seq; (void)album;
    printf("[sim] headset now playing: %u/%u \"%s\" by %s (%u s)\n",
           n, total, title, artist, len_ms / 1000);
}
void bt_play_status(int st, uint32_t pos_ms)
{
    static const char *names[] = { "stopped", "playing", "paused" };
    (void)pos_ms;
    if (st == bt_np_state) return;
    bt_np_state = st;
    printf("[sim] headset play status: %s\n", st >= 0 && st < 3 ? names[st] : "?");
}

bool sim_bt_button(const char *name)
{
    static const char *names[] = { "", "play", "pause", "stop", "next", "prev",
                                   "ffwd", "rewind", "volup", "voldown" };
    for (int c = 1; c < (int)(sizeof names / sizeof *names); c++) {
        if (strcmp(name, names[c])) continue;
        uint8_t next = (uint8_t)((bt_cq_head + 1) % sizeof bt_cmdq);
        if (bt_st == BT_CONNECTED && next != bt_cq_tail) {
            bt_cmdq[bt_cq_head] = (uint8_t)c;
            bt_cq_head = next;
        }
        return true;
    }
    return false;
}

void sim_bt_volume(int abs_vol)
{
    if (!bt_has_abs() || abs_vol == bt_hs_abs) return;
    bt_hs_abs = abs_vol;
    bt_hs_report = (abs_vol * VOLUME_STEPS + 63) / 127;
}

/* ---------------- audio ---------------- */
static int16_t  abuf[AUDIO_NUM_BUFS][AUDIO_BUF_FRAMES * 2];
static int      alen[AUDIO_NUM_BUFS];
static int      a_head, a_tail, a_count, a_consumed;   /* frames consumed in tail buf */
static bool     a_paused;
static uint32_t a_rate = 44100;
static FILE    *wav;
static uint32_t wav_frames;
static double   a_frac;
void (*sim_audio_sink)(const int16_t *frames, int n, uint32_t rate);

void audio_init(void) {}
void audio_set_rate(uint32_t hz) { a_rate = hz; printf("[sim] audio rate %u\n", hz); }
int16_t *audio_buffer_get(void) { return a_count < AUDIO_NUM_BUFS ? abuf[a_head] : NULL; }
int audio_buffer_frames(void) { return AUDIO_BUF_FRAMES; }
void audio_buffer_put(int16_t *b, int frames)
{
    (void)b;
    alen[a_head] = frames;
    a_head = (a_head + 1) % AUDIO_NUM_BUFS;
    a_count++;
}
int audio_queued_frames(void)
{
    int n = 0;
    for (int i = 0, k = a_tail; i < a_count; i++, k = (k + 1) % AUDIO_NUM_BUFS) n += alen[k];
    return n - a_consumed;
}
void audio_flush(void) { a_head = a_tail = a_count = a_consumed = 0; }
void audio_pause(bool p) { a_paused = p; }

void sim_audio_open(const char *path)
{
    wav = fopen(path, "wb");
    static const uint8_t zero[44];
    if (wav) fwrite(zero, 1, 44, wav);
}

void sim_audio_close(void)
{
    if (!wav) return;
    uint32_t data = wav_frames * 4;
    uint8_t h[44] = "RIFF";
    uint32_t v;
    v = 36 + data; memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    uint16_t s = 1; memcpy(h + 20, &s, 2);
    s = 2; memcpy(h + 22, &s, 2);
    memcpy(h + 24, &a_rate, 4);
    v = a_rate * 4; memcpy(h + 28, &v, 4);
    s = 4; memcpy(h + 32, &s, 2);
    s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, 44, wav);
    fclose(wav);
    wav = NULL;
}

/* Consume dt ms worth of audio in real-time order. */
static void audio_consume(uint32_t dt)
{
    if (a_paused) return;
    a_frac += (double)a_rate * dt / 1000.0;
    int want = (int)a_frac;
    a_frac -= want;
    while (want > 0 && a_count > 0) {
        int avail = alen[a_tail] - a_consumed;
        int n = want < avail ? want : avail;
        if (wav) fwrite(abuf[a_tail] + 2 * a_consumed, 4, (size_t)n, wav);
        if (sim_audio_sink) sim_audio_sink(abuf[a_tail] + 2 * a_consumed, n, a_rate);
        wav_frames += (uint32_t)n;
        a_consumed += n;
        want -= n;
        if (a_consumed >= alen[a_tail]) {
            a_consumed = 0;
            a_tail = (a_tail + 1) % AUDIO_NUM_BUFS;
            a_count--;
        }
    }
}
uint32_t sim_audio_frames(void) { return wav_frames; }

void sim_step(uint32_t dt)
{
    vclock += dt;
    player_task();
    audio_consume(dt);
}

/* ---------------- vfs (POSIX) ---------------- */
#ifndef SIM_FATFS
struct vfs_file { FILE *f; uint32_t size; };
struct vfs_dir  { DIR *d; char path[600]; };

static void host_path(char *out, size_t n, const char *p)
{
    snprintf(out, n, "%s%s", sim_root, p);
}

bool vfs_mount(void) { return true; }
void vfs_unmount(void) {}

vfs_file *vfs_open(const char *path, int mode)
{
    char hp[600];
    host_path(hp, sizeof hp, path);
    FILE *f = fopen(hp, mode == VFS_WRITE ? "w+b" : "rb");
    if (!f) return NULL;
    vfs_file *v = malloc(sizeof *v);
    v->f = f;
    fseek(f, 0, SEEK_END);
    v->size = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    return v;
}
int vfs_read(vfs_file *f, void *b, int n) { return (int)fread(b, 1, (size_t)n, f->f); }
int vfs_write(vfs_file *f, const void *b, int n)
{
    int r = (int)fwrite(b, 1, (size_t)n, f->f);
    long p = ftell(f->f);
    if ((uint32_t)p > f->size) f->size = (uint32_t)p;
    return r;
}
bool vfs_seek(vfs_file *f, uint32_t pos) { return fseek(f->f, (long)pos, SEEK_SET) == 0; }
uint32_t vfs_tell(vfs_file *f) { return (uint32_t)ftell(f->f); }
uint32_t vfs_size(vfs_file *f) { return f->size; }
void vfs_close(vfs_file *f) { fclose(f->f); free(f); }

vfs_dir *vfs_opendir(const char *path)
{
    char hp[600];
    host_path(hp, sizeof hp, path);
    DIR *d = opendir(hp);
    if (!d) return NULL;
    vfs_dir *v = malloc(sizeof *v);
    v->d = d;
    snprintf(v->path, sizeof v->path, "%s", hp);
    return v;
}
bool vfs_readdir(vfs_dir *d, vfs_dirent *e)
{
    struct dirent *de;
    while ((de = readdir(d->d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char fp[1024];
        struct stat st;
        snprintf(fp, sizeof fp, "%s/%s", d->path, de->d_name);
        if (stat(fp, &st)) continue;
        snprintf(e->name, sizeof e->name, "%s", de->d_name);
        e->is_dir = S_ISDIR(st.st_mode);
        e->hidden = false;
        e->size = (uint32_t)st.st_size;
        return true;
    }
    return false;
}
void vfs_closedir(vfs_dir *d) { closedir(d->d); free(d); }
bool vfs_mkdir(const char *path)
{
    char hp[600];
    host_path(hp, sizeof hp, path);
    return mkdir(hp, 0755) == 0;
}
bool vfs_remove(const char *path)
{
    char hp[600];
    host_path(hp, sizeof hp, path);
    return unlink(hp) == 0;
}
bool vfs_rename(const char *a, const char *b)
{
    char ha[600], hb[600];
    host_path(ha, sizeof ha, a);
    host_path(hb, sizeof hb, b);
    return rename(ha, hb) == 0;
}
#endif /* else: src/target/vfs_fatfs.c over a disk image */
