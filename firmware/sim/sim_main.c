/* Desktop simulator driven by a script of click-wheel actions.
 *
 *   ipodsim <card_dir> <script> [out_dir]
 *
 * The screen shown during each blocking delay of a second or more (the
 * splash at startup and wake) is saved as <out_dir>/splash_N.ppm.
 *
 * Script commands (one per line, '#' comments):
 *   wait <ms>                 advance time
 *   scroll <steps>            spin the wheel (+ clockwise, - counter)
 *   put <file> <target> <st>  Wi-Fi Sync: PUT a card file to any target
 *   click <btn>               btn: menu play next prev select
 *   hold <btn> <ms>           press and hold
 *   hold_switch on|off
 *   usb on|off                a computer is (dis)connected
 *   picotool bootsel|reboot   picotool asks for the bootloader or a restart
 *   shot <name>               write <out_dir>/<name>.ppm
 *   expect_audio_ms <min>     fail if less audio than this was produced
 *   bt_button <btn>           headset button: play pause stop next prev
 *                             ffwd rewind volup voldown
 *   bt_volume <0..127>        volume changed on the headset
 *   get <path> <status>       Wi-Fi Sync: browser GET, fail unless <status>
 *   upload <file> <path> <status>
 *                             Wi-Fi Sync: PUT <file> (relative to the card)
 *                             to /upload/<path>; %XX escapes in both
 *   songs <n>                 fail unless the library has <n> songs
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../src/core/app.h"
#include "../src/core/hal.h"
#include "../src/core/input.h"
#include "../src/core/library.h"
#include "../src/core/player.h"
#include "../src/core/websync.h"
#include "sim.h"

#define TICK 5

static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += TICK) {
        sim_step(TICK);
        app_tick();
    }
}

static uint8_t btn(const char *s)
{
    if (!strcmp(s, "menu")) return BTN_MENU;
    if (!strcmp(s, "play")) return BTN_PLAY;
    if (!strcmp(s, "next")) return BTN_NEXT;
    if (!strcmp(s, "prev")) return BTN_PREV;
    if (!strcmp(s, "select")) return BTN_SELECT;
    fprintf(stderr, "bad button %s\n", s);
    exit(2);
}

static const char *out_dir;
static void delay_shot(uint32_t ms)
{
    static int n;
    char path[512];
    if (ms < 1000) return;
    snprintf(path, sizeof path, "%s/splash_%d.ppm", out_dir, ++n);
    sim_screenshot(path);
}

static void url_decode(const char *s, char *out, size_t n)
{
    size_t o = 0;
    for (; *s && o + 1 < n; s++) {
        unsigned v;
        if (*s == '%' && sscanf(s + 1, "%2x", &v) == 1) { out[o++] = (char)v; s += 2; }
        else out[o++] = *s;
    }
    out[o] = 0;
}

/* Plays the browser for Wi-Fi Sync: sends one request through websync, in
 * TCP-sized pieces with the app running in between, and returns the
 * reply's status (-1 if the server isn't up). */
static char reply_text[128];       /* the last reply's body */

static int http(const char *method, const char *target, const char *local)
{
    reply_text[0] = 0;
    if (wifi_state() != WIFI_READY) return -1;
    ws_conn *c = ws_open();
    if (!c) return -1;
    FILE *f = NULL;
    long size = 0;
    if (local) {
        char rel[256], path[512];
        url_decode(local, rel, sizeof rel);
        snprintf(path, sizeof path, "%s/%s", sim_root, rel);
        if (!(f = fopen(path, "rb"))) { perror(path); ws_close(c); return -1; }
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
    }
    char req[700];
    int n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: ripod.local\r\n"
                     "User-Agent: sim\r\nContent-Length: %ld\r\n\r\n", method, target, size);
    ws_input(c, req, n);
    char buf[1460];
    size_t got;
    while (f && (got = fread(buf, 1, sizeof buf, f)) > 0) {
        ws_input(c, buf, (int)got);
        run(TICK);
    }
    if (f) fclose(f);
    char resp[512] = "";
    size_t rlen = 0;
    const uint8_t *d;
    while ((n = ws_output(c, &d)) > 0) {
        size_t k = rlen + (size_t)n < sizeof resp - 1 ? (size_t)n : sizeof resp - 1 - rlen;
        memcpy(resp + rlen, d, k);
        rlen += k;
        ws_sent(c, n);
    }
    resp[rlen] = 0;
    const char *body = strstr(resp, "\r\n\r\n");
    if (body && strlen(body + 4) < 120) snprintf(reply_text, sizeof reply_text, "%s", body + 4);
    bool done = ws_finished(c);
    ws_close(c);
    int status = 0;
    if (!done || sscanf(resp, "HTTP/1.1 %d", &status) != 1) return 0;
    return status;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <card_dir> <script> [out_dir]\n", argv[0]);
        return 2;
    }
    sim_root = argv[1];
#ifdef SIM_FATFS
    { extern const char *image_path; image_path = argv[1]; }
#endif
    const char *out = argc > 3 ? argv[3] : ".";
    mkdir(out, 0755);
    out_dir = out;
    sim_delay_hook = delay_shot;
    FILE *sf = fopen(argv[2], "r");
    if (!sf) { perror(argv[2]); return 2; }

    char path[512];
    snprintf(path, sizeof path, "%s/audio_out.wav", out);
    sim_audio_open(path);
    player_init();
    audio_init();
    app_init();
    run(100);

    char line[256];
    uint8_t pos = 0;
    int rc = 0;
    while (fgets(line, sizeof line, sf)) {
        char cmd[32] = "", a1[160] = "", a2[160] = "", a3[16] = "";
        if (line[0] == '#' || sscanf(line, "%31s %159s %159s %15s", cmd, a1, a2, a3) < 1) continue;
        uint32_t now = hal_millis();
        if (!strcmp(cmd, "wait")) {
            run((uint32_t)atoi(a1));
        } else if (!strcmp(cmd, "scroll")) {
            int steps = atoi(a1), dir = steps < 0 ? -1 : 1;
            sim_wheel_push(now, 0, true, pos);
            for (int i = 0; i < abs(steps) * 4; i++) {
                pos = (uint8_t)((pos + 96 + dir) % 96);
                sim_wheel_push(now + 20 + (uint32_t)i * 20, 0, true, pos);
            }
            sim_wheel_push(now + 40 + (uint32_t)abs(steps) * 80, 0, false, 0);
            run(80 + (uint32_t)abs(steps) * 80);
        } else if (!strcmp(cmd, "click")) {
            sim_wheel_push(now, btn(a1), false, 0);
            sim_wheel_push(now + 60, 0, false, 0);
            run(120);
        } else if (!strcmp(cmd, "hold")) {
            uint32_t ms = (uint32_t)atoi(a2);
            sim_wheel_push(now, btn(a1), false, 0);
            sim_wheel_push(now + ms, 0, false, 0);
            run(ms + 50);
        } else if (!strcmp(cmd, "hold_switch")) {
            sim_set_hold(!strcmp(a1, "on"));
            run(20);
        } else if (!strcmp(cmd, "usb")) {
            sim_set_usb_host(!strcmp(a1, "on"));
            run(50);
        } else if (!strcmp(cmd, "picotool")) {
            sim_usb_reboot_request(!strcmp(a1, "bootsel") ? USB_REBOOT_BOOTLOADER : USB_REBOOT_FIRMWARE);
            run(50);
        } else if (!strcmp(cmd, "bt_button")) {
            if (!sim_bt_button(a1)) { fprintf(stderr, "unknown headset button: %s\n", a1); rc = 2; }
            run(50);
        } else if (!strcmp(cmd, "bt_volume")) {
            sim_bt_volume(atoi(a1));
            run(50);
        } else if (!strcmp(cmd, "get") || !strcmp(cmd, "upload") || !strcmp(cmd, "put")) {
            bool up = strcmp(cmd, "get") != 0;
            char target[200];
            snprintf(target, sizeof target, "%s%s", !strcmp(cmd, "upload") ? "/upload/" : "",
                     up ? a2 : a1);
            int want = atoi(up ? a3 : a2);
            int got = http(up ? "PUT" : "GET", target, up ? a1 : NULL);
            if (got != want) {
                printf("FAIL: %s %s: %d, expected %d (%s)\n", cmd, target, got, want, reply_text);
                rc = 1;
            } else {
                printf("[sim] wifi: %s %s -> %d%s%s\n", up ? "PUT" : "GET", target, got,
                       reply_text[0] && got != 200 ? ": " : "", got != 200 ? reply_text : "");
            }
        } else if (!strcmp(cmd, "songs")) {
            uint32_t n = lib_track_count();
            if (n != (uint32_t)atoi(a1)) {
                printf("FAIL: %u songs, expected %s\n", n, a1);
                rc = 1;
            } else {
                printf("[sim] library: %u songs\n", n);
            }
        } else if (!strcmp(cmd, "shot")) {
            snprintf(path, sizeof path, "%s/%s.ppm", out, a1);
            run(300);   /* let periodic redraws happen */
            sim_screenshot(path);
            printf("[sim] %s\n", path);
        } else if (!strcmp(cmd, "expect_audio_ms")) {
            uint32_t ms = (uint32_t)((uint64_t)sim_audio_frames() * 1000 / 44100);
            if (ms < (uint32_t)atoi(a1)) {
                printf("FAIL: only %u ms of audio produced\n", ms);
                rc = 1;
            } else {
                printf("[sim] audio produced: %u ms\n", ms);
            }
        } else {
            fprintf(stderr, "unknown command: %s\n", cmd);
            rc = 2;
        }
    }
    sim_audio_close();
    return rc;
}
