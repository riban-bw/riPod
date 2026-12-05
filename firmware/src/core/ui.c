/* iPod-style menu interface: a stack of list views plus Now Playing. */
#include "ui.h"
#include <stdio.h>
#include "app.h"
#include <string.h>
#include "config.h"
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
       K_SETTINGS, K_ABOUT, K_NOWPLAYING, K_BLUETOOTH };

#define ITEM_SUB 1          /* draw ">" chevron */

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

static int main_count(void) { return have_queue() ? 5 : 4; }

static const char *onoff(int v) { return v ? "On" : "Off"; }

/* Settings has a Bluetooth entry only on targets with a radio. Update
 * Firmware is always last. */
/* Settings: 0-5 fixed, then Bluetooth and Wi-Fi Sync if the radio is
 * there, then Update Firmware last. */
static int settings_count(void) { return 7 + bt_available() + wifi_available(); }
#define SET_UPDATE (settings_count() - 1)
#define SET_WIFI   (wifi_available() ? settings_count() - 2 : -1)

/* Bluetooth view: On/Off, Search, then the devices found. */
static int bt_rows(void) { return settings.bt_on ? 2 + bt_device_count() : 1; }

static bool bt_is_current(const uint8_t addr[6])
{
    uint8_t a[6];
    return bt_connected_addr(a) && !memcmp(a, addr, 6);
}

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
        static const char *const items[] = { "Music", "Shuffle Songs", "Settings", "About", "Now Playing" };
        snprintf(text, tn, "%s", items[i]);
        return i == 1 ? 0 : ITEM_SUB;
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
        if (i == SET_WIFI)   { snprintf(text, tn, "Wi-Fi Sync"); return 0; }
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
        case 4: snprintf(text, tn, "Version"); snprintf(right, rn, "%s", FW_VERSION); break;
        }
        return 0;
    }
    }
    return 0;
}

static const row_t *get_row(view_t *v, int i)
{
    bool cacheable = v->kind != K_SETTINGS && v->kind != K_ABOUT && v->kind != K_MAIN &&
                     v->kind != K_BLUETOOTH;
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

static void draw_lock(int x, int y, int h)
{
    int w = h * 3 / 4;
    gfx_round_rect(x + w / 4, y, w / 2, h / 2, C_TEXT);
    gfx_fill(x, y + h / 3, w, h - h / 3, C_TEXT);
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
    if (hal_hold_switch()) draw_lock(UI_MARGIN / 2 + ih + 4, iy - 1, ih + 2);
    int bx = LCD_W - UI_MARGIN / 2 - 2 * ih - 4;            /* battery */
    draw_battery(bx, iy, ih);
    draw_bt(bx - 6 - BT_ICON_W(ih + 2), iy - 1, ih + 2);
    /* The title is centred in the space between the widest left-hand
     * icons (state + lock) and the right-hand ones (Bluetooth + battery). */
    int tx = LCD_W - (bx - 6 - BT_ICON_W(ih + 2)) + 2;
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
        gfx_text_center(&FONT_MENU, 0, y, LCD_W, "No songs", C_DIM);
        gfx_text_center(&FONT_SMALL, 0, y + FONT_MENU.height, LCD_W,
                        "Copy music to the card", C_DIM);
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

static void render(void)
{
    view_t *v = top();
    if (v->kind == K_NOWPLAYING) draw_now_playing();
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

static void select_item(view_t *v, int i)
{
    group_t g;
    switch (v->kind) {
    case K_MAIN:
        switch (i) {
        case 0: push(K_MUSIC, "Music", 4, 0, 0, 0, 0); break;
        case 1: if (lib_track_count()) play_list(IDX_TITLE, 0, lib_track_count(), 0, true); break;
        case 2: push(K_SETTINGS, "Settings", settings_count(), 0, 0, 0, 0); break;
        case 3: push(K_ABOUT, "About", 5, 0, 0, 0, 0); break;
        case 4: open_now_playing(); break;
        }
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
        if (i == SET_WIFI)   { app_wifi_sync(); return; }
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

void ui_event(const event_t *e)
{
    view_t *v = top();
    dirty = true;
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
    if (v->kind == K_BLUETOOTH) {              /* devices appear while searching */
        int n = bt_rows();
        if (n != v->count) { v->count = n; if (v->sel >= n) v->sel = n - 1; dirty = true; }
    }
    uint32_t period = v->kind == K_NOWPLAYING ? 250 : v->kind == K_BLUETOOTH ? 500 : 2000;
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
