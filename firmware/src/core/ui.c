/* iPod-style menu interface: a stack of list views plus Now Playing. */
#include "ui.h"
#include <stdio.h>
#include "app.h"
#include <string.h>
#include "config.h"
#include "dlna.h"
#include "fwupdate.h"
#include "gfx.h"
#include "hal.h"
#include "library.h"
#include "player.h"
#include "settings.h"

/* ---- palette ---- */
#define C_BG        RGB(255, 255, 255)
#define C_TEXT      RGB(16, 16, 16)
#define C_DIM       RGB(110, 110, 115)
#define C_SEL_TOP   RGB(96, 166, 240)
#define C_SEL_BOT   RGB(28, 100, 212)
#define C_SEL_TEXT  RGB(255, 255, 255)
#define C_BAR_TOP   RGB(252, 252, 252)
#define C_BAR_BOT   RGB(196, 202, 210)
#define C_BAR_LINE  RGB(130, 136, 146)
#define C_PROG_TOP  RGB(120, 180, 245)
#define C_PROG_BOT  RGB(30, 104, 214)
#define C_TRACK     RGB(225, 228, 233)
#define C_BATT      RGB(60, 180, 70)
#define C_BATT_LOW  RGB(220, 50, 40)
#define C_BT_ON     RGB(150, 155, 165)  /* Bluetooth on, no headset      */
#define C_BT_LINK   RGB(28, 100, 212)   /* headset connected              */

/* ---- views ---- */
enum { K_MAIN, K_MUSIC, K_ARTISTS, K_ARTIST_ALBUMS, K_ALBUMS, K_GENRES, K_TRACKS,
       K_SETTINGS, K_ABOUT, K_NOWPLAYING, K_BLUETOOTH, K_WIFI, K_PASSWORD,
       K_SERVERS, K_DLNA };

#define ITEM_SUB  1         /* draw ">" chevron */
#define ITEM_LOCK 2         /* draw a padlock (a secured Wi-Fi network) */

typedef struct {
    int      kind;
    char     title[48];
    int      count, sel, top;
    uint32_t gen;           /* identifies the view for the label cache */
    uint32_t a, b, c, d;    /* kind-specific parameters                */
} view_t;

static view_t   stack[10];
static int      depth;
static uint32_t gen_counter;
static bool     dirty = true;
static uint32_t last_draw, now_ms;

static lib_handle_t lh;
static bool         lh_ok;

/* Now Playing state */
static bool     scrub;
static uint32_t scrub_until, vol_until;
static uint32_t np_seq;

/* ---- label cache: avoids re-reading SD for rows already on screen ---- */
typedef struct {
    uint32_t gen;
    int      idx;
    uint8_t  flags;
    char     text[80];
    char     right[24];
} row_t;
#define CACHE_N 24
static row_t cache[CACHE_N];
static int   cache_next;

static view_t *top(void) { return &stack[depth - 1]; }

/* ------------------------------------------------------------------ */
static void push(int kind, const char *title, int count, uint32_t a, uint32_t b,
                 uint32_t c, uint32_t d)
{
    if (depth >= (int)(sizeof stack / sizeof stack[0])) return;
    view_t *v = &stack[depth++];
    memset(v, 0, sizeof *v);
    v->kind = kind;
    snprintf(v->title, sizeof v->title, "%s", title);
    v->count = count;
    v->gen = ++gen_counter;
    v->a = a; v->b = b; v->c = c; v->d = d;
    scrub = false;
    dirty = true;
}

static void pop(void)
{
    if (depth > 1) depth--;
    scrub = false;
    dirty = true;
}

static bool have_queue(void)
{
    player_info_t pi;
    player_get_info(&pi);
    return pi.have_queue;
}

/* Main menu: Media Servers only while Wi-Fi is on, Now Playing only with
 * a queue. */
enum { M_MUSIC, M_SHUFFLE, M_SERVERS, M_SETTINGS, M_ABOUT, M_NOWPLAYING };
static bool show_servers(void) { return wifi_available() && settings.wifi_on; }
static int main_count(void) { return 4 + show_servers() + have_queue(); }
static int main_item(int i)
{
    if (!show_servers() && i >= M_SERVERS) i++;
    return i;
}

static const char *onoff(int v) { return v ? "On" : "Off"; }

/* Settings: 0-5 fixed, then Bluetooth and Wi-Fi if the radio is there,
 * Previous Firmware if one is kept, then Update Firmware last. */
static bool show_prev(void) { return fwu_previous() != NULL; }
static int settings_count(void) { return 7 + bt_available() + wifi_available() + show_prev(); }
#define SET_UPDATE (settings_count() - 1)
#define SET_PREV   (show_prev() ? settings_count() - 2 : -1)
#define SET_WIFI   (wifi_available() ? settings_count() - 2 - show_prev() : -1)

/* Bluetooth view: On/Off, Search, then the devices found. */
static int bt_rows(void) { return settings.bt_on ? 2 + bt_device_count() : 1; }

static bool bt_is_current(const uint8_t addr[6])
{
    uint8_t a[6];
    return bt_connected_addr(a) && !memcmp(a, addr, 6);
}

/* ---- Wi-Fi view: On/Off, then (when on) Wi-Fi Sync, Search, and the
 * networks found. The saved network is listed first while it is joined
 * or joining, even before a scan finds it. */
enum { W_ONOFF, W_SYNC, W_SEARCH, W_FIRST_NET };
typedef struct { char ssid[33]; bool secure; } wnet_t;
static wnet_t wnets[WIFI_MAX_NETWORKS + 1];
static int    wnet_count;

static bool wifi_current(const char *ssid)
{
    wifi_state_t st = wifi_state();
    return settings.wifi_auto && st != WIFI_OFF && st != WIFI_IDLE &&
           !strcmp(ssid, settings.wifi_ssid);
}

static void wifi_refresh(void)
{
    wnet_count = 0;
    if (wifi_current(settings.wifi_ssid)) {
        snprintf(wnets[0].ssid, sizeof wnets[0].ssid, "%s", settings.wifi_ssid);
        wnets[0].secure = settings.wifi_pass[0] != 0;
        wnet_count = 1;
    }
    int n = wifi_network_count();
    for (int i = 0; i < n && wnet_count < (int)(sizeof wnets / sizeof wnets[0]); i++) {
        wnet_t *w = &wnets[wnet_count];
        if (!wifi_network(i, w->ssid, sizeof w->ssid, NULL, &w->secure)) break;
        if (wnet_count && !strcmp(w->ssid, wnets[0].ssid) && wifi_current(w->ssid)) {
            wnets[0].secure = w->secure;                /* already listed */
            continue;
        }
        wnet_count++;
    }
}

static int wifi_rows(void)
{
    if (!settings.wifi_on) return 1;
    wifi_refresh();
    return W_FIRST_NET + wnet_count;
}

static const char *wifi_status_text(void)
{
    switch (wifi_state()) {
    case WIFI_READY:    return "Connected";
    case WIFI_JOINING:  return "Joining";
    case WIFI_NO_NET:   return "Not Found";
    case WIFI_BAD_PASS: return "Wrong Password";
    case WIFI_FAILED:   return "Failed";
    default:            return NULL;
    }
}

/* ---- DLNA ---- */
static dlna_server_t servers[DLNA_MAX_SERVERS];
static int           server_count, cur_server, next_queue;

static void fmt_time(char *b, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(b, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
                            (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(b, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

/* Produces the label for row i of view v. */
static uint8_t make_label(view_t *v, int i, char *text, size_t tn, char *right, size_t rn)
{
    static const char *const music_items[] = { "Artists", "Albums", "Songs", "Genres" };
    group_t g;
    track_t t;
    text[0] = right[0] = 0;
    switch (v->kind) {
    case K_MAIN: {
        static const char *const items[] = { "Music", "Shuffle Songs", "Media Servers",
                                             "Settings", "About", "Now Playing" };
        int m = main_item(i);
        snprintf(text, tn, "%s", items[m]);
        return m == M_SHUFFLE ? 0 : ITEM_SUB;
    }
    case K_MUSIC:
        snprintf(text, tn, "%s", music_items[i]);
        return ITEM_SUB;
    case K_ARTISTS:
    case K_ALBUMS:
    case K_GENRES: {
        int grp = v->kind == K_ARTISTS ? GRP_ARTIST : v->kind == K_ALBUMS ? GRP_ALBUM : GRP_GENRE;
        if (lh_ok && lib_get_group(&lh, grp, (uint32_t)i, &g)) snprintf(text, tn, "%s", g.name);
        return ITEM_SUB;
    }
    case K_ARTIST_ALBUMS:
        if (i == 0) { snprintf(text, tn, "All Songs"); return ITEM_SUB; }
        if (lh_ok && lib_get_group(&lh, GRP_ARTALB, v->c + (uint32_t)i - 1, &g))
            snprintf(text, tn, "%s", g.name);
        return ITEM_SUB;
    case K_TRACKS: {
        int id = lh_ok ? lib_index_id(&lh, (int)v->a, v->b + (uint32_t)i) : -1;
        if (id >= 0 && lib_get_track(&lh, (uint16_t)id, &t)) {
            snprintf(text, tn, "%s", t.title);
            fmt_time(right, rn, t.duration_ms);
        }
        return 0;
    }
    case K_SETTINGS: {
        static const char *const rep[] = { "Off", "One", "All" };
        switch (i) {
        case 0: snprintf(text, tn, "Shuffle"); snprintf(right, rn, "%s", settings.shuffle ? "Songs" : "Off"); break;
        case 1: snprintf(text, tn, "Repeat");  snprintf(right, rn, "%s", rep[settings.repeat % 3]); break;
        case 2: {
            int s = settings_backlight_s[settings.backlight];
            snprintf(text, tn, "Backlight Timer");
            if (s) snprintf(right, rn, "%d sec", s); else snprintf(right, rn, "Always On");
            break;
        }
        case 3: snprintf(text, tn, "Brightness");
                snprintf(right, rn, "%d%%", settings.brightness); break;
        case 4: snprintf(text, tn, "Clicker"); snprintf(right, rn, "%s", onoff(settings.clicker)); break;
        case 5: snprintf(text, tn, "Rescan Library"); break;
        }
        if (i == SET_UPDATE) { snprintf(text, tn, "Update Firmware"); return 0; }
        if (i == SET_PREV) {
            snprintf(text, tn, "Previous Firmware");
            snprintf(right, rn, "%s", fwu_previous());
            return 0;
        }
        if (i == SET_WIFI) {
            snprintf(text, tn, "Wi-Fi");
            snprintf(right, rn, "%s", wifi_state() == WIFI_READY ? "Connected" : onoff(settings.wifi_on));
            return ITEM_SUB;
        }
        switch (i) {
        case 6: snprintf(text, tn, "Bluetooth");
                snprintf(right, rn, "%s", bt_state() == BT_CONNECTED ? "Connected" : onoff(settings.bt_on));
                return ITEM_SUB;
        }
        return 0;
    }
    case K_BLUETOOTH: {
        uint8_t addr[6];
        if (i == 0) {
            snprintf(text, tn, "Bluetooth");
            snprintf(right, rn, "%s", onoff(settings.bt_on));
        } else if (i == 1) {
            snprintf(text, tn, "Search for Devices");
            if (bt_scanning()) snprintf(right, rn, "Searching");
        } else if (bt_device(i - 2, text, (int)tn, addr)) {
            if (!text[0]) snprintf(text, tn, "%02X:%02X:%02X:%02X:%02X:%02X",
                                   addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
            if (bt_is_current(addr))
                snprintf(right, rn, "%s", bt_state() == BT_CONNECTED ? "Connected" : "Connecting");
        }
        return 0;
    }
    case K_WIFI:
        if (i == W_ONOFF) {
            snprintf(text, tn, "Wi-Fi");
            snprintf(right, rn, "%s", onoff(settings.wifi_on));
        } else if (i == W_SYNC) {
            snprintf(text, tn, "Wi-Fi Sync");
            return ITEM_SUB;
        } else if (i == W_SEARCH) {
            snprintf(text, tn, "Search for Networks");
            if (wifi_scanning()) snprintf(right, rn, "Searching");
        } else if (i - W_FIRST_NET < wnet_count) {
            const wnet_t *w = &wnets[i - W_FIRST_NET];
            snprintf(text, tn, "%s", w->ssid);
            const char *st = wifi_current(w->ssid) ? wifi_status_text() : NULL;
            if (st) snprintf(right, rn, "%s", st);
            return w->secure ? ITEM_LOCK : 0;
        }
        return 0;
    case K_SERVERS:
        if (i < server_count) snprintf(text, tn, "%s", servers[i].name);
        return ITEM_SUB;
    case K_DLNA:
        if (!dlna_record((int)v->a, (uint32_t)i, &t)) return 0;
        snprintf(text, tn, "%s", t.title);
        if (t.codec == 0) return ITEM_SUB;          /* a folder */
        if (t.duration_ms) fmt_time(right, rn, t.duration_ms);
        return 0;
    case K_ABOUT: {
        int mv = hal_battery_mv();
        switch (i) {
        case 0: snprintf(text, tn, "Songs");   snprintf(right, rn, "%lu", (unsigned long)lib_track_count()); break;
        case 1: snprintf(text, tn, "Artists"); snprintf(right, rn, "%lu", (unsigned long)lib_group_count(GRP_ARTIST)); break;
        case 2: snprintf(text, tn, "Albums");  snprintf(right, rn, "%lu", (unsigned long)lib_group_count(GRP_ALBUM)); break;
        case 3: {
            int pct = hal_battery_pct();
            unsigned cv = (unsigned)(mv < 0 ? 0 : mv > 9999 ? 9999 : mv) / 10;   /* centivolts */
            char pc[8] = "";
            if (pct >= 0) snprintf(pc, sizeof pc, "%u%%  ", (unsigned)pct % 1000u);
            snprintf(text, tn, "Battery");
            snprintf(right, rn, "%s%u.%02u V%s", pc, cv / 100, cv % 100, hal_charging() ? " +" : "");
            break;
        }
        case 4: snprintf(text, tn, "Version"); snprintf(right, rn, "%s", fwu_running_version()); break;
        }
        return 0;
    }
    }
    return 0;
}

static const row_t *get_row(view_t *v, int i)
{
    bool cacheable = v->kind != K_SETTINGS && v->kind != K_ABOUT && v->kind != K_MAIN &&
                     v->kind != K_BLUETOOTH && v->kind != K_WIFI;
    if (cacheable)
        for (int k = 0; k < CACHE_N; k++)
            if (cache[k].gen == v->gen && cache[k].idx == i) return &cache[k];
    row_t *r = &cache[cache_next];
    cache_next = (cache_next + 1) % CACHE_N;
    r->gen = cacheable ? v->gen : 0;
    r->idx = i;
    r->flags = make_label(v, i, r->text, sizeof r->text, r->right, sizeof r->right);
    return r;
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */

/* The fuel gauge's state of charge if there is one, else a rough linear
 * estimate from the cell voltage. */
static int battery_pct(void)
{
    int p = hal_battery_pct();
    if (p >= 0) return p;
    p = (hal_battery_mv() - 3450) * 100 / (4150 - 3450);
    return p < 0 ? 0 : p > 100 ? 100 : p;
}

static void draw_battery(int x, int y, int h)
{
    int w = h * 2;
    gfx_round_rect(x, y, w, h, C_TEXT);
    gfx_fill(x + w, y + h / 3, 2, h - 2 * (h / 3), C_TEXT);
    int pct = battery_pct();
    int fw = (w - 4) * pct / 100;
    gfx_gradient(x + 2, y + 2, fw, h - 4, pct < 15 ? C_BATT_LOW : RGB(140, 220, 130),
                 pct < 15 ? C_BATT_LOW : C_BATT);
    if (hal_charging()) {                      /* small lightning mark */
        int cx = x + w / 2, cy = y + h / 2;
        gfx_fill(cx - 1, y + 1, 2, h / 2, C_TEXT);
        gfx_fill(cx - 2, cy - 1, 5, 2, C_TEXT);
        gfx_fill(cx, cy, 2, h / 2 - 1, C_TEXT);
    }
}

static void draw_lock(int x, int y, int h, color_t c)
{
    int w = h * 3 / 4;
    gfx_round_rect(x + w / 4, y, w / 2, h / 2, c);
    gfx_fill(x, y + h / 3, w, h - h / 3, c);
}

/* 2-pixel-wide line, for the Bluetooth rune. */
static void draw_line(int x0, int y0, int x1, int y1, color_t c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_fill(x0, y0, 2, 1, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Bluetooth rune, w wide and h tall: grey while the radio is on, blue with
 * a headset connected, blinking while connecting. Nothing when it's off. */
#define BT_ICON_W(h) ((h) / 2 + 2)
static bool draw_bt(int x, int y, int h)
{
    if (!bt_available()) return false;
    bt_state_t st = bt_state();
    if (st == BT_OFF) return false;
    color_t c = st == BT_CONNECTED ? C_BT_LINK
              : st == BT_CONNECTING && (now_ms / 500) % 2 ? C_BT_LINK : C_BT_ON;
    int w = h / 2, cx = x + w / 2, q = h / 4;
    draw_line(cx, y, cx, y + h - 1, c);                    /* spine            */
    draw_line(cx, y, x + w, y + q, c);                     /* upper arrowhead  */
    draw_line(x + w, y + q, x, y + h - 1 - q, c);
    draw_line(cx, y + h - 1, x + w, y + h - 1 - q, c);     /* lower arrowhead  */
    draw_line(x + w, y + h - 1 - q, x, y + q, c);
    return true;
}

/* Wi-Fi fan (a dot and two arcs), w wide and h tall: grey while the radio
 * is on, blue when connected, blinking while joining. Nothing when off. */
#define WIFI_ICON_W(h) ((h) * 3 / 2)
static bool draw_wifi(int x, int y, int h)
{
    if (!wifi_available()) return false;
    wifi_state_t st = wifi_state();
    if (st == WIFI_OFF) return false;
    color_t c = st == WIFI_READY ? C_BT_LINK
              : st == WIFI_JOINING && (now_ms / 500) % 2 ? C_BT_LINK : C_BT_ON;
    int w = WIFI_ICON_W(h), cx = x + w / 2, by = y + h - 1;
    int r1 = h * 2 / 10, r2a = h * 45 / 100, r2b = h * 62 / 100, r3a = h * 83 / 100, r3b = h;
    for (int py = y; py <= by; py++) {
        int dy = by - py;
        for (int px = x; px < x + w; px++) {
            int dx = px - cx, d2 = dx * dx + dy * dy;
            if (d2 <= r1 * r1 ||
                ((dx < 0 ? -dx : dx) <= dy &&
                 ((d2 >= r2a * r2a && d2 <= r2b * r2b) || (d2 >= r3a * r3a && d2 < r3b * r3b))))
                gfx_fill(px, py, 1, 1, c);
        }
    }
    return true;
}

static void draw_status_icon(int x, int y, int h)
{
    player_info_t pi;
    player_get_info(&pi);
    if (pi.state == PS_PLAYING) {
        gfx_tri_right(x, y, h, C_TEXT);
    } else if (pi.state == PS_PAUSED) {
        gfx_fill(x, y, h / 3, h, C_TEXT);
        gfx_fill(x + h / 2, y, h / 3, h, C_TEXT);
    }
}

static void draw_titlebar(const char *title)
{
    gfx_gradient(0, 0, LCD_W, UI_TITLE_H - 1, C_BAR_TOP, C_BAR_BOT);
    gfx_hline(0, UI_TITLE_H - 1, LCD_W, C_BAR_LINE);
    int ih = UI_TITLE_H / 2;
    int iy = (UI_TITLE_H - ih) / 2;
    draw_status_icon(UI_MARGIN / 2 + 2, iy, ih | 1);
    if (hal_hold_switch()) draw_lock(UI_MARGIN / 2 + ih + 4, iy - 1, ih + 2, C_TEXT);
    int bx = LCD_W - UI_MARGIN / 2 - 2 * ih - 4;            /* battery */
    draw_battery(bx, iy, ih);
    int rx = bx - 6;                                        /* radio icons */
    if (draw_bt(rx - BT_ICON_W(ih + 2), iy - 1, ih + 2)) rx -= BT_ICON_W(ih + 2) + 6;
    if (draw_wifi(rx - WIFI_ICON_W(ih + 2), iy - 1, ih + 2)) rx -= WIFI_ICON_W(ih + 2) + 6;
    /* The title is centred between margins as wide as the right-hand icons
     * (radios + battery), always wider than the left-hand ones (state +
     * lock); at least as wide as the battery and one radio icon. */
    if (rx > bx - 12 - BT_ICON_W(ih + 2)) rx = bx - 12 - BT_ICON_W(ih + 2);
    int tx = LCD_W - rx;
    int ty = (UI_TITLE_H - FONT_TITLE.height) / 2;
    gfx_text_center(&FONT_TITLE, tx, ty, LCD_W - 2 * tx, title, C_TEXT);
}

static void draw_chevron(int x, int y, int h, color_t c)
{
    /* thin ">" two pixels wide */
    for (int j = 0; j < h; j++) {
        int d = j < h / 2 ? j : h - 1 - j;
        gfx_fill(x + d / 1, y + j, 2, 1, c);
    }
}

static void draw_list(view_t *v)
{
    draw_titlebar(v->title);
    gfx_fill(0, UI_TITLE_H, LCD_W, LCD_H - UI_TITLE_H, C_BG);
    if (v->count == 0) {
        int y = UI_TITLE_H + (LCD_H - UI_TITLE_H) / 2 - FONT_MENU.height;
        const char *l1 = "No songs", *l2 = "Copy music to the card";
        if (v->kind == K_SERVERS) { l1 = "No media servers"; l2 = "Is the server on this network?"; }
        else if (v->kind == K_DLNA) { l1 = "Nothing to play"; l2 = "No folders or songs the riPod can play"; }
        gfx_text_center(&FONT_MENU, 0, y, LCD_W, l1, C_DIM);
        gfx_text_center(&FONT_SMALL, 0, y + FONT_MENU.height, LCD_W, l2, C_DIM);
        return;
    }
    if (v->sel < v->top) v->top = v->sel;
    if (v->sel >= v->top + UI_ROWS) v->top = v->sel - UI_ROWS + 1;
    bool bar = v->count > UI_ROWS;
    int sbw = bar ? 7 : 0;
    int right_edge = LCD_W - UI_MARGIN - sbw;
    for (int r = 0; r < UI_ROWS && v->top + r < v->count; r++) {
        int i = v->top + r;
        int y = UI_TITLE_H + r * UI_ROW_H;
        bool sel = i == v->sel;
        if (sel) gfx_gradient(0, y, LCD_W - sbw, UI_ROW_H, C_SEL_TOP, C_SEL_BOT);
        color_t fg = sel ? C_SEL_TEXT : C_TEXT;
        const row_t *row = get_row(v, i);
        int ty = y + (UI_ROW_H - FONT_MENU.height) / 2;
        int rx = right_edge;
        if (row->flags & ITEM_SUB) {
            int ch = UI_ROW_H / 3;
            draw_chevron(rx - ch / 2 - 2, y + (UI_ROW_H - ch) / 2, ch, sel ? C_SEL_TEXT : C_DIM);
            rx -= ch / 2 + 8;
        }
        if (row->flags & ITEM_LOCK) {
            int lh = FONT_SMALL.height * 2 / 3;
            draw_lock(rx - lh, y + (UI_ROW_H - lh) / 2, lh, sel ? C_SEL_TEXT : C_DIM);
            rx -= lh + 8;
        }
        if (row->right[0]) {
            int sy = y + (UI_ROW_H - FONT_SMALL.height) / 2;
            int w = gfx_text_width(&FONT_SMALL, row->right);
            gfx_text(&FONT_SMALL, rx - w, sy, row->right, sel ? C_SEL_TEXT : C_DIM, 0);
            rx -= w + 8;
        }
        gfx_text(&FONT_MENU, UI_MARGIN, ty, row->text, fg, rx - UI_MARGIN);
    }
    if (bar) {
        int x = LCD_W - sbw, y0 = UI_TITLE_H, h = LCD_H - UI_TITLE_H;
        gfx_fill(x, y0, sbw, h, C_TRACK);
        gfx_vline(x, y0, h, C_BAR_LINE);
        int th = h * UI_ROWS / v->count;
        if (th < 8) th = 8;
        int ty = y0 + (h - th) * v->top / (v->count - UI_ROWS);
        gfx_gradient(x + 1, ty, sbw - 1, th, C_PROG_TOP, C_PROG_BOT);
    }
}

static void draw_progress(int x, int y, int w, int h, uint32_t pos, uint32_t len, bool diamond)
{
    gfx_fill(x, y, w, h, C_TRACK);
    gfx_round_rect(x, y, w, h, C_BAR_LINE);
    int fw = len ? (int)((uint64_t)(w - 2) * pos / len) : 0;
    if (fw > w - 2) fw = w - 2;
    if (!diamond) {
        gfx_gradient(x + 1, y + 1, fw, h - 2, C_PROG_TOP, C_PROG_BOT);
    } else {
        int cx = x + 1 + fw, r = h / 2 + 2;
        for (int j = -r; j <= r; j++) {
            int hw = r - (j < 0 ? -j : j);
            gfx_hline(cx - hw, y + h / 2 + j, 2 * hw + 1, C_PROG_BOT);
        }
    }
}

static void draw_now_playing(void)
{
    player_info_t pi;
    player_get_info(&pi);
    draw_titlebar("Now Playing");
    gfx_fill(0, UI_TITLE_H, LCD_W, LCD_H - UI_TITLE_H, C_BG);
    if (!pi.have_queue) {
        gfx_text_center(&FONT_MENU, 0, LCD_H / 2 - FONT_MENU.height / 2, LCD_W, "Nothing playing", C_DIM);
        return;
    }
    char b[32], b2[32];
    int x = UI_MARGIN, w = LCD_W - 2 * UI_MARGIN;
    int y = UI_TITLE_H + 6;
    snprintf(b, sizeof b, "%lu of %lu", (unsigned long)pi.qpos + 1, (unsigned long)pi.qlen);
    gfx_text(&FONT_SMALL, x, y, b, C_DIM, w);
    if (pi.shuffle) gfx_text_right(&FONT_SMALL, LCD_W - UI_MARGIN, y, "Shuffle", C_DIM);
    int bh = 11;
    int by = LCD_H - FONT_SMALL.height - bh - 14;

    /* Title / artist / album block centred between the counter and bar. */
    int top_y = y + FONT_SMALL.height;
    int block = FONT_NP.height + 2 * FONT_MENU.height;
    int ty = top_y + (by - top_y - block) / 2;
    gfx_text(&FONT_NP, x, ty, pi.title, C_TEXT, w);
    ty += FONT_NP.height;
    gfx_text(&FONT_MENU, x, ty, pi.artist, C_TEXT, w);
    ty += FONT_MENU.height;
    gfx_text(&FONT_MENU, x, ty, pi.album, C_DIM, w);
    if (now_ms < vol_until) {
        /* volume overlay: speaker icons + bar */
        int v = player_get_volume();
        int ix = x;
        gfx_fill(ix, by + bh / 4, bh / 2, bh / 2, C_TEXT);
        gfx_tri_right(ix, by - 1, bh + 2, C_TEXT);   /* crude speaker */
        draw_progress(x + bh + 6, by, w - 2 * (bh + 6), bh, (uint32_t)v, VOLUME_STEPS, false);
        gfx_text_right(&FONT_SMALL, LCD_W - UI_MARGIN, by + bh / 2 - FONT_SMALL.height / 2, "+", C_TEXT);
        snprintf(b, sizeof b, "Volume %d", v * 100 / VOLUME_STEPS);
        gfx_text_center(&FONT_SMALL, 0, by + bh + 2, LCD_W, b, C_DIM);
        return;
    }
    draw_progress(x, by, w, bh, pi.pos_ms, pi.len_ms, scrub);
    fmt_time(b, sizeof b, pi.pos_ms);
    uint32_t rem = pi.len_ms > pi.pos_ms ? pi.len_ms - pi.pos_ms : 0;
    b2[0] = '-';
    fmt_time(b2 + 1, sizeof b2 - 1, rem);
    gfx_text(&FONT_SMALL, x, by + bh + 2, b, C_TEXT, 0);
    gfx_text_right(&FONT_SMALL, LCD_W - UI_MARGIN, by + bh + 2, b2, C_TEXT);
}

/* ---- Password entry --------------------------------------------------
 * The wheel turns a ring of characters, followed by Join and Delete.
 * SELECT types the character under the cursor (or runs Join/Delete),
 * PLAY deletes, PREV/NEXT jump between the sets (a-z, A-Z, 0-9, symbols,
 * actions) and MENU cancels. */
static const char *const pw_sets[] = {
    "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789",
    " !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~",
};
#define PW_SETS   4
#define PW_CHARS  (26 + 26 + 10 + 33)
#define PW_JOIN   PW_CHARS
#define PW_DELETE (PW_CHARS + 1)
#define PW_RING   (PW_CHARS + 2)
#define PW_MIN    8                         /* WPA2 passphrase length */
#define PW_MAX    63

static struct {
    char ssid[33];
    char text[PW_MAX + 1];
    int  len, pos;
} pw;

static int pw_set_start(int set)
{
    int a = 0;
    for (int k = 0; k < set && k < PW_SETS; k++) a += (int)strlen(pw_sets[k]);
    return a;
}
static int pw_set_of(int pos)
{
    for (int k = 0; k < PW_SETS; k++) if (pos < pw_set_start(k + 1)) return k;
    return PW_SETS;                          /* the actions */
}
static char pw_char(int pos)
{
    int k = pw_set_of(pos);
    return k < PW_SETS ? pw_sets[k][pos - pw_set_start(k)] : 0;
}
static bool pw_valid(void) { return pw.len >= PW_MIN && pw.len <= PW_MAX; }

/* The label of ring position pos, for the strip. */
static const char *pw_label(int pos, char *b)
{
    if (pos == PW_JOIN) return "Join";
    if (pos == PW_DELETE) return "Delete";
    b[0] = pw_char(pos);
    b[1] = 0;
    return b[0] == ' ' ? "Space" : b;
}

static void draw_password(void)
{
    draw_titlebar("Password");
    gfx_fill(0, UI_TITLE_H, LCD_W, LCD_H - UI_TITLE_H, C_BG);
    int x = UI_MARGIN, w = LCD_W - 2 * UI_MARGIN, y = UI_TITLE_H + 8;
    char b[64];
    snprintf(b, sizeof b, "For %s", pw.ssid);
    gfx_text(&FONT_SMALL, x, y, b, C_DIM, w);
    y += FONT_SMALL.height + 4;

    /* The field: the end of the text if it doesn't fit, then the cursor. */
    int fh = FONT_MENU.height + 8;
    gfx_fill(x, y, w, fh, RGB(255, 255, 255));
    gfx_round_rect(x, y, w, fh, C_BAR_LINE);
    const char *t = pw.text;
    while (*t && gfx_text_width(&FONT_MENU, t) > w - 16) t++;
    int tw = gfx_text(&FONT_MENU, x + 6, y + 4, t, C_TEXT, w - 12);
    if ((now_ms / 500) % 2 == 0) gfx_fill(x + 6 + tw + 1, y + 4, 2, FONT_MENU.height, C_TEXT);
    y += fh + 3;
    snprintf(b, sizeof b, "%d character%s", pw.len, pw.len == 1 ? "" : "s");
    gfx_text(&FONT_SMALL, x, y, b, C_DIM, w / 2);
    if (!pw_valid()) gfx_text_right(&FONT_SMALL, LCD_W - UI_MARGIN, y, "8 to 63 to join", C_DIM);

    /* The strip: the selected entry centred, its neighbours either side. */
    int sh = UI_ROW_H + 6, sy = y + FONT_SMALL.height + 12;
    gfx_fill(0, sy, LCD_W, sh, C_TRACK);
    gfx_hline(0, sy, LCD_W, C_BAR_LINE);
    gfx_hline(0, sy + sh - 1, LCD_W, C_BAR_LINE);
    char lb[2];
    const char *lab = pw_label(pw.pos, lb);
    int cw = FONT_MENU.height + 4;
    int selw = gfx_text_width(&FONT_MENU, lab) + 12;
    if (selw < cw) selw = cw;
    int sx = (LCD_W - selw) / 2;
    gfx_gradient(sx, sy + 1, selw, sh - 2, C_SEL_TOP, C_SEL_BOT);
    gfx_text_center(&FONT_MENU, sx, sy + (sh - FONT_MENU.height) / 2, selw, lab, C_SEL_TEXT);
    for (int dir = -1; dir <= 1; dir += 2) {
        int edge = dir > 0 ? sx + selw : sx;
        for (int k = 1; k < 24; k++) {
            int p = ((pw.pos + dir * k) % PW_RING + PW_RING) % PW_RING;
            const char *l = pw_label(p, lb);
            int ew = gfx_text_width(&FONT_MENU, l) + 12;
            if (ew < cw) ew = cw;
            int ex = dir > 0 ? edge : edge - ew;
            if (ex > LCD_W || ex + ew < 0) break;
            bool action = p >= PW_CHARS;
            color_t c = p == PW_JOIN && !pw_valid() ? C_BAR_LINE : action ? C_SEL_BOT : C_TEXT;
            gfx_text_center(&FONT_MENU, ex, sy + (sh - FONT_MENU.height) / 2, ew, l, c);
            edge = dir > 0 ? ex + ew : ex;
        }
    }

    /* What the buttons do. */
    int hy = LCD_H - 2 * FONT_SMALL.height - 6;
    gfx_text_center(&FONT_SMALL, 0, hy, LCD_W, "SELECT types  \xC2\xB7  PLAY deletes", C_DIM);
    gfx_text_center(&FONT_SMALL, 0, hy + FONT_SMALL.height + 2, LCD_W,
                    "PREV/NEXT: a  A  1  #  Join  \xC2\xB7  MENU cancels", C_DIM);
}

static void render(void)
{
    view_t *v = top();
    if (v->kind == K_NOWPLAYING) draw_now_playing();
    else if (v->kind == K_PASSWORD) draw_password();
    else draw_list(v);
    lcd_update(0, LCD_H);
}

/* ------------------------------------------------------------------ */
/* Actions                                                             */
/* ------------------------------------------------------------------ */

static void open_now_playing(void)
{
    if (top()->kind != K_NOWPLAYING) push(K_NOWPLAYING, "Now Playing", 0, 0, 0, 0, 0);
    np_seq = 0;
}

static void play_list(uint8_t idx, uint32_t start, uint32_t count, uint32_t at, bool shuffle)
{
    tracklist_t l = { idx, start, count };
    player_play(&l, at, shuffle);
    open_now_playing();
}

/* ---- Wi-Fi actions ---- */

static void wifi_save_and_join(const char *ssid, const char *pass)
{
    snprintf(settings.wifi_ssid, sizeof settings.wifi_ssid, "%s", ssid);
    snprintf(settings.wifi_pass, sizeof settings.wifi_pass, "%s", pass);
    settings.wifi_auto = 1;
    settings_save();
    wifi_join(ssid, pass);
}

static void pw_open(const char *ssid)
{
    memset(&pw, 0, sizeof pw);
    snprintf(pw.ssid, sizeof pw.ssid, "%s", ssid);
    if (!strcmp(ssid, settings.wifi_ssid)) {          /* saved: start from it */
        snprintf(pw.text, sizeof pw.text, "%s", settings.wifi_pass);
        pw.len = (int)strlen(pw.text);
        pw.pos = PW_JOIN;
    }
    push(K_PASSWORD, "Password", 1, 0, 0, 0, 0);
}

static void pw_delete(void)
{
    if (pw.len) pw.text[--pw.len] = 0;
}

static void pw_select(void)
{
    if (pw.pos == PW_DELETE) { pw_delete(); return; }
    if (pw.pos == PW_JOIN) {
        if (!pw_valid()) return;
        wifi_save_and_join(pw.ssid, pw.text);
        memset(&pw, 0, sizeof pw);
        pop();                                     /* back to the networks */
        return;
    }
    if (pw.len < PW_MAX) {
        pw.text[pw.len++] = pw_char(pw.pos);
        pw.text[pw.len] = 0;
    }
}

static void pw_jump(int dir)
{
    int set = pw_set_of(pw.pos);
    if (dir < 0 && pw.pos != pw_set_start(set)) { pw.pos = pw_set_start(set); return; }
    set = (set + dir + PW_SETS + 1) % (PW_SETS + 1);
    pw.pos = pw_set_start(set);
}

static void wifi_select(view_t *v, int i)
{
    if (i == W_ONOFF) {
        settings.wifi_on ^= 1;
        wifi_enable(settings.wifi_on);
        if (settings.wifi_on) {
            if (settings.wifi_auto && settings.wifi_ssid[0])
                wifi_join(settings.wifi_ssid, settings.wifi_pass);
            wifi_scan();
        }
        settings_save();
    } else if (i == W_SYNC) {
        app_wifi_sync();
        return;
    } else if (i == W_SEARCH) {
        wifi_scan();
    } else if (i - W_FIRST_NET < wnet_count) {
        wnet_t w = wnets[i - W_FIRST_NET];
        wifi_state_t st = wifi_state();
        if (wifi_current(w.ssid) && (st == WIFI_READY || st == WIFI_JOINING)) {
            wifi_leave();                          /* selecting it again: leave */
            settings.wifi_auto = 0;
            settings_save();
        } else if (!w.secure) {
            wifi_save_and_join(w.ssid, "");
        } else {
            pw_open(w.ssid);
            return;
        }
    }
    v->count = wifi_rows();
    if (v->sel >= v->count) v->sel = v->count - 1;
}

/* ---- Media Servers (DLNA) ---- */

static void dlna_progress(uint32_t done, uint32_t total)
{
    char b[40];
    if (total) snprintf(b, sizeof b, "%lu of %lu", (unsigned long)done, (unsigned long)total);
    else snprintf(b, sizeof b, "%lu", (unsigned long)done);
    ui_message("Media Servers", "Loading", b);
}

static void open_servers(void)
{
    if (wifi_state() != WIFI_READY) {
        ui_message("Media Servers", "Not connected", "Join a network in Settings > Wi-Fi");
        hal_delay_ms(1500);
        return;
    }
    ui_message("Media Servers", "Searching", "Looking for media servers on the network");
    server_count = dlna_discover(servers, DLNA_MAX_SERVERS, 3000);
    push(K_SERVERS, "Media Servers", server_count, 0, 0, 0, 0);
}

/* Lists a server folder into level file `level` and shows it. */
static void open_folder(const char *title, const char *id, int level)
{
    if (level >= DLNA_LEVELS) {
        ui_message("Media Servers", "Too many folders deep", NULL);
        hal_delay_ms(1500);
        return;
    }
    ui_message("Media Servers", "Loading", title);
    int n = dlna_browse(&servers[cur_server], id, level, dlna_progress);
    if (n < 0) {
        ui_message("Media Servers", "The server didn't answer", servers[cur_server].name);
        hal_delay_ms(1500);
        return;
    }
    push(K_DLNA, title, n, (uint32_t)level, 0, 0, 0);
}

static void dlna_select(view_t *v, int i)
{
    static track_t t;
    if (!dlna_record((int)v->a, (uint32_t)i, &t)) return;
    if (t.codec == 0) { open_folder(t.title, t.path, (int)v->a + 1); return; }
    /* A song: queue the folder's songs, from this one. Two queue files
     * alternate so the player never reads one while it is rewritten. */
    uint32_t pos;
    int q = next_queue;
    int n = dlna_make_queue((int)v->a, (uint32_t)i, q, &pos);
    if (n <= 0) return;
    next_queue ^= 1;
    play_list(IDX_DLNA, (uint32_t)q, (uint32_t)n, pos, settings.shuffle);
}

static void select_item(view_t *v, int i)
{
    group_t g;
    switch (v->kind) {
    case K_MAIN:
        switch (main_item(i)) {
        case M_MUSIC:      push(K_MUSIC, "Music", 4, 0, 0, 0, 0); break;
        case M_SHUFFLE:    if (lib_track_count()) play_list(IDX_TITLE, 0, lib_track_count(), 0, true); break;
        case M_SERVERS:    open_servers(); break;
        case M_SETTINGS:   push(K_SETTINGS, "Settings", settings_count(), 0, 0, 0, 0); break;
        case M_ABOUT:      push(K_ABOUT, "About", 5, 0, 0, 0, 0); break;
        case M_NOWPLAYING: open_now_playing(); break;
        }
        break;
    case K_WIFI:
        wifi_select(v, i);
        break;
    case K_SERVERS:
        if (i < server_count) {
            cur_server = i;
            open_folder(servers[i].name, "0", 0);  /* "0": the root folder */
        }
        break;
    case K_DLNA:
        dlna_select(v, i);
        break;
    case K_MUSIC:
        switch (i) {
        case 0: push(K_ARTISTS, "Artists", (int)lib_group_count(GRP_ARTIST), 0, 0, 0, 0); break;
        case 1: push(K_ALBUMS, "Albums", (int)lib_group_count(GRP_ALBUM), 0, 0, 0, 0); break;
        case 2: push(K_TRACKS, "Songs", (int)lib_track_count(), IDX_TITLE, 0, 0, 0); break;
        case 3: push(K_GENRES, "Genres", (int)lib_group_count(GRP_GENRE), 0, 0, 0, 0); break;
        }
        break;
    case K_ARTISTS:
        if (lh_ok && lib_get_group(&lh, GRP_ARTIST, (uint32_t)i, &g))
            push(K_ARTIST_ALBUMS, g.name, (int)g.sub_count + 1, g.start, g.count, g.sub_first, 0);
        break;
    case K_ARTIST_ALBUMS:
        if (i == 0) push(K_TRACKS, v->title, (int)v->b, IDX_ARTIST, v->a, 0, 0);
        else if (lh_ok && lib_get_group(&lh, GRP_ARTALB, v->c + (uint32_t)i - 1, &g))
            push(K_TRACKS, g.name, (int)g.count, IDX_ARTIST, g.start, 0, 0);
        break;
    case K_ALBUMS:
        if (lh_ok && lib_get_group(&lh, GRP_ALBUM, (uint32_t)i, &g))
            push(K_TRACKS, g.name, (int)g.count, IDX_ALBUM, g.start, 0, 0);
        break;
    case K_GENRES:
        if (lh_ok && lib_get_group(&lh, GRP_GENRE, (uint32_t)i, &g))
            push(K_TRACKS, g.name, (int)g.count, IDX_GENRE, g.start, 0, 0);
        break;
    case K_TRACKS:
        play_list((uint8_t)v->a, v->b, (uint32_t)v->count, (uint32_t)i, settings.shuffle);
        break;
    case K_SETTINGS:
        if (i == SET_UPDATE) { app_firmware_update(); return; }
        if (i == SET_PREV)   { app_previous_firmware(); return; }
        if (i == SET_WIFI)   { push(K_WIFI, "Wi-Fi", wifi_rows(), 0, 0, 0, 0); return; }
        switch (i) {
        case 0: settings.shuffle ^= 1; player_set_shuffle(settings.shuffle); break;
        case 1: settings.repeat = (settings.repeat + 1) % 3; player_set_repeat(settings.repeat); break;
        case 2: settings.backlight = (settings.backlight + 1) % SETTINGS_BACKLIGHT_N; break;
        case 3:
            settings.brightness = settings.brightness >= 100 ? 20 : settings.brightness + 20;
            lcd_backlight(settings.brightness);
            break;
        case 4: settings.clicker ^= 1; break;
        case 5: ui_scan_library(); return;
        case 6: push(K_BLUETOOTH, "Bluetooth", bt_rows(), 0, 0, 0, 0); return;
        }
        settings_save();
        dirty = true;
        break;
    case K_BLUETOOTH: {
        uint8_t addr[6];
        char name[2];
        if (i == 0) {
            static const uint8_t none[6];
            settings.bt_on ^= 1;
            bt_enable(settings.bt_on);
            if (settings.bt_on && memcmp(settings.bt_addr, none, 6)) bt_connect(settings.bt_addr);
            settings_save();
            v->count = bt_rows();
        } else if (i == 1) {
            bt_scan();
        } else if (bt_device(i - 2, name, sizeof name, addr)) {
            if (bt_is_current(addr)) bt_disconnect();
            else bt_connect(addr);
        }
        dirty = true;
        break;
    }
    }
}

/* ------------------------------------------------------------------ */
/* Public                                                              */
/* ------------------------------------------------------------------ */

void ui_lib_close(void)
{
    if (lh_ok) lib_close(&lh);
    lh_ok = false;
    memset(cache, 0, sizeof cache);
}

void ui_lib_reopen(void)
{
    ui_lib_close();
    if (lib_load()) lh_ok = lib_open(&lh);
    depth = 0;
    push(K_MAIN, FW_NAME, main_count(), 0, 0, 0, 0);
}

void ui_init(void)
{
    ui_lib_reopen();
}

void ui_invalidate(void) { dirty = true; }
void ui_show_volume(void) { vol_until = now_ms + 1500; dirty = true; }

void ui_show_now_playing(void) { open_now_playing(); }

void ui_message3(const char *title, const char *l1, const char *l2, const char *l3)
{
    draw_titlebar(title);
    gfx_fill(0, UI_TITLE_H, LCD_W, LCD_H - UI_TITLE_H, C_BG);
    int y = UI_TITLE_H + (LCD_H - UI_TITLE_H) / 2 - FONT_MENU.height;
    if (l3) y -= (FONT_SMALL.height + 4) / 2;
    if (l1) gfx_text_center(&FONT_MENU, 0, y, LCD_W, l1, C_TEXT);
    y += FONT_MENU.height + 4;
    if (l2) gfx_text_center(&FONT_SMALL, UI_MARGIN, y, LCD_W - 2 * UI_MARGIN, l2, C_DIM);
    y += FONT_SMALL.height + 4;
    if (l3) gfx_text_center(&FONT_SMALL, UI_MARGIN, y, LCD_W - 2 * UI_MARGIN, l3, C_DIM);
    lcd_update(0, LCD_H);
}

void ui_message(const char *title, const char *l1, const char *l2)
{
    ui_message3(title, l1, l2, NULL);
}

/* Splash: up to SPLASH_LINES lines from SPLASH_FILE (UTF-8, any line
 * endings), centred; the first line large. Blank lines at the start and end
 * are dropped. A missing, unreadable or blank file gives FW_NAME. */
void ui_splash(void)
{
    char buf[256];
    int n = 0;
    vfs_file *f = vfs_open(SPLASH_FILE, VFS_READ);
    if (f) {
        n = vfs_read(f, buf, sizeof buf - 1);
        vfs_close(f);
        if (n < 0) n = 0;
    }
    buf[n] = 0;
    char *s = buf;
    if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;         /* UTF-8 BOM */

    const char *line[SPLASH_LINES];
    int count = 0, last = -1;
    while (*s && count < SPLASH_LINES) {
        char *e = s + strcspn(s, "\r\n");
        char end = *e;
        *e = 0;
        while (*s == ' ' || *s == '\t') s++;
        for (char *t = e; t > s && (t[-1] == ' ' || t[-1] == '\t'); ) *--t = 0;
        if (*s || count) line[count++] = s;               /* skip leading blanks */
        if (*s) last = count - 1;
        if (!end) break;
        s = e + 1;
        if (end == '\r' && *s == '\n') s++;
    }
    count = last + 1;                                     /* drop trailing blanks */
    if (!count) { line[0] = FW_NAME; count = 1; }

    int h = FONT_NP.height + (count - 1) * (FONT_MENU.height + 2);
    int y = (LCD_H - h) / 2;
    gfx_fill(0, 0, LCD_W, LCD_H, C_BG);
    gfx_text_center(&FONT_NP, UI_MARGIN, y, LCD_W - 2 * UI_MARGIN, line[0], C_TEXT);
    y += FONT_NP.height + 2;
    for (int i = 1; i < count; i++, y += FONT_MENU.height + 2)
        gfx_text_center(&FONT_MENU, UI_MARGIN, y, LCD_W - 2 * UI_MARGIN, line[i], C_DIM);
    lcd_update(0, LCD_H);
}

static uint32_t scan_last;
static void scan_progress(const char *phase, const char *detail, uint32_t done, uint32_t total)
{
    uint32_t t = hal_millis();
    if (t - scan_last < 150 && done != total) return;
    scan_last = t;
    draw_titlebar("Updating Library");
    gfx_fill(0, UI_TITLE_H, LCD_W, LCD_H - UI_TITLE_H, C_BG);
    int y = UI_TITLE_H + 30;
    gfx_text_center(&FONT_MENU, 0, y, LCD_W, phase, C_TEXT);
    y += FONT_MENU.height + 6;
    char b[48];
    if (total) {
        draw_progress(UI_MARGIN * 2, y, LCD_W - 4 * UI_MARGIN, 11, done, total, false);
        snprintf(b, sizeof b, "%lu%%", (unsigned long)((uint64_t)done * 100 / total));
    } else {
        snprintf(b, sizeof b, "%lu songs found", (unsigned long)done);
    }
    y += 18;
    gfx_text_center(&FONT_SMALL, 0, y, LCD_W, b, C_DIM);
    y += FONT_SMALL.height + 2;
    gfx_text_center(&FONT_SMALL, UI_MARGIN, y, LCD_W - 2 * UI_MARGIN, detail, C_DIM);
    lcd_update(0, LCD_H);
}

void ui_scan_library(void)
{
    player_shutdown();
    ui_lib_close();
    scan_last = 0;
    bool ok = lib_scan(scan_progress);
    if (!ok) {
        ui_message("Library", "Scan failed", "Check the card and try again");
        hal_delay_ms(2000);
    }
    settings.r_valid = 0;
    ui_lib_reopen();
}

static void seek_hold(int dir, uint32_t held_ms)
{
    int32_t step = held_ms > 5000 ? 15000 : held_ms > 2000 ? 6000 : 2000;
    player_seek_rel(dir * step);
}

/* The password screen has its own controls (see draw_password). */
static void password_event(const event_t *e)
{
    if (e->type == EV_SCROLL) {
        pw.pos = ((pw.pos + e->delta) % PW_RING + PW_RING) % PW_RING;
        if (e->delta && settings.clicker) hal_click();
    } else if (e->type == EV_CLICK) {
        switch (e->btn) {
        case BTN_MENU:   memset(&pw, 0, sizeof pw); pop(); break;
        case BTN_SELECT: if (settings.clicker) hal_click(); pw_select(); break;
        case BTN_PLAY:   pw_delete(); break;
        case BTN_NEXT:   pw_jump(+1); break;
        case BTN_PREV:   pw_jump(-1); break;
        }
    }
}

void ui_event(const event_t *e)
{
    view_t *v = top();
    dirty = true;
    if (v->kind == K_PASSWORD) { password_event(e); return; }
    switch (e->type) {
    case EV_SCROLL:
        if (v->kind == K_NOWPLAYING) {
            if (scrub) {
                player_seek_rel(e->raw * 3000);
                scrub_until = now_ms + 3000;
            } else {
                player_set_volume(player_get_volume() + e->raw);
                settings.volume = (uint8_t)player_get_volume();
                vol_until = now_ms + 1500;
            }
        } else if (v->count > 0) {
            int old = v->sel;
            v->sel += e->delta;
            if (v->sel < 0) v->sel = 0;
            if (v->sel >= v->count) v->sel = v->count - 1;
            if (v->sel != old && settings.clicker) hal_click();
        }
        break;
    case EV_CLICK:
        switch (e->btn) {
        case BTN_MENU:   pop(); break;
        case BTN_PLAY:   player_toggle(); break;
        case BTN_NEXT:   player_next(); break;
        case BTN_PREV:   player_prev(); break;
        case BTN_SELECT:
            if (v->kind == K_NOWPLAYING) {
                scrub = !scrub;
                scrub_until = now_ms + 3000;
            } else if (v->count > 0) {
                if (settings.clicker) hal_click();
                select_item(v, v->sel);
            }
            break;
        }
        break;
    case EV_HOLD:
    case EV_REPEAT:
        if (e->btn == BTN_NEXT) seek_hold(+1, e->held_ms);
        else if (e->btn == BTN_PREV) seek_hold(-1, e->held_ms);
        break;
    default:
        break;
    }
}

void ui_tick(uint32_t now)
{
    now_ms = now;
    view_t *v = top();
    if (v->kind == K_MAIN) {
        int n = main_count();
        if (n != v->count) { v->count = n; if (v->sel >= n) v->sel = n - 1; dirty = true; }
    }
    if (scrub && now > scrub_until) { scrub = false; dirty = true; }
    /* Now Playing and the title-bar status refresh periodically. */
    if (v->kind == K_BLUETOOTH || v->kind == K_WIFI) {   /* found while searching */
        int n = v->kind == K_BLUETOOTH ? bt_rows() : wifi_rows();
        if (n != v->count) { v->count = n; if (v->sel >= n) v->sel = n - 1; dirty = true; }
    }
    uint32_t period = v->kind == K_NOWPLAYING || v->kind == K_PASSWORD ? 250
                    : v->kind == K_BLUETOOTH || v->kind == K_WIFI ? 500 : 2000;
    /* The player runs on the other core: redraw when its state changes. */
    static pstate_t last_state;
    player_info_t pi;
    player_get_info(&pi);
    if (pi.state != last_state) { last_state = pi.state; dirty = true; }
    /* Title-bar Bluetooth icon: redraw on a change, and blink while
     * connecting. */
    static bt_state_t last_bt;
    bt_state_t bs = bt_available() ? bt_state() : BT_OFF;
    if (bs != last_bt) { last_bt = bs; dirty = true; }
    if (bs == BT_CONNECTING && period > 500) period = 500;
    static wifi_state_t last_wifi;              /* and the same for Wi-Fi */
    wifi_state_t wst = wifi_available() ? wifi_state() : WIFI_OFF;
    if (wst != last_wifi) { last_wifi = wst; dirty = true; }
    if (wst == WIFI_JOINING && period > 500) period = 500;
    if (v->kind == K_NOWPLAYING) {
        if (pi.track_seq != np_seq) { np_seq = pi.track_seq; dirty = true; }
        if (vol_until && now >= vol_until) { vol_until = 0; dirty = true; }
    }
    if (dirty || now - last_draw >= period) {
        dirty = false;
        last_draw = now;
        render();
    }
}
