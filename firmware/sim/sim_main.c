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
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../src/core/app.h"
#include "../src/core/hal.h"
#include "../src/core/input.h"
#include "../src/core/player.h"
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
        char cmd[32] = "", a1[64] = "", a2[64] = "";
        if (line[0] == '#' || sscanf(line, "%31s %63s %63s", cmd, a1, a2) < 1) continue;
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
