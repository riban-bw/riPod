/* Interactive desktop simulator: the firmware core in an SDL2 window, driven
 * by the keyboard and mouse wheel, with live audio.
 *
 *   ipodsim-gui [-s scale] [-m] <card_dir|image> [shot_dir]
 *
 *   -s scale   integer window scale (default 2)
 *   -m         mute: no audio device is opened
 *
 * The virtual clock follows wall-clock time. Keys map to click-wheel
 * buttons with real press/release, so long presses (hold PLAY to sleep,
 * hold NEXT to fast-forward) work as on the device. */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/core/app.h"
#include "../src/core/config.h"
#include "../src/core/hal.h"
#include "../src/core/input.h"
#include "../src/core/player.h"
#include "sim.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#define TICK        5       /* ms per sim step, as in the scripted simulator */
#define MAX_CATCHUP 250     /* ms of sim time run per frame before resyncing */
#define TOUCH_IDLE  300     /* ms after the last scroll before lifting the finger */
#define BORDER      16

/* SDL and the display server leak by design; keep ASan quiet about it. */
const char *__asan_default_options(void) { return "detect_leaks=0"; }

static SDL_Window   *win;
static SDL_Renderer *ren;
static SDL_Texture  *tex;
static uint8_t       rgb[LCD_W * LCD_H * 3];
static uint32_t      last_present;
static bool          quit;

static const char *help =
    "Keys:\n"
    "  Up / Down, k / j, mouse wheel   turn the click wheel\n"
    "  Enter                           SELECT (centre button)\n"
    "  Esc, Backspace, m               MENU\n"
    "  Space, p                        PLAY/PAUSE (hold 2 s to sleep)\n"
    "  Left / Right                    PREV / NEXT (hold to seek)\n"
    "  h                               toggle the HOLD switch\n"
    "  s, F12                          save a screenshot (.ppm)\n"
    "  q, Ctrl+Q, close window         quit\n";

/* ---------------- display ---------------- */
static void set_title(void)
{
    char t[96];
    snprintf(t, sizeof t, "%s %s simulator%s", FW_NAME, FW_VERSION,
             hal_hold_switch() ? "  [HOLD]" : "");
    SDL_SetWindowTitle(win, t);
}

static void present(void)
{
    sim_fb_rgb(rgb, true);
    SDL_UpdateTexture(tex, NULL, rgb, LCD_W * 3);
    SDL_SetRenderDrawColor(ren, 40, 40, 44, 255);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, NULL, NULL);   /* logical size handles scale */
    SDL_RenderPresent(ren);
    last_present = SDL_GetTicks();
}

/* Called by the HAL on every lcd_update(). Keeps the window alive during
 * long blocking work such as the library scan. */
static void lcd_hook(void)
{
    if (SDL_GetTicks() - last_present < 30) return;
    SDL_PumpEvents();
    if (SDL_HasEvent(SDL_QUIT)) exit(0);
    present();
#ifdef __EMSCRIPTEN__
    emscripten_sleep(0);                     /* let the browser draw */
#endif
}

/* Blocking delays in the firmware (splash, "Goodbye") take real time. */
static void delay_hook(uint32_t ms)
{
    present();
    for (uint32_t end = SDL_GetTicks() + ms; !quit && (int32_t)(end - SDL_GetTicks()) > 0; ) {
        SDL_PumpEvents();
        if (SDL_HasEvent(SDL_QUIT)) exit(0);
        SDL_Delay(10);
    }
}

/* ---------------- audio ---------------- */
static SDL_AudioDeviceID adev;
static uint32_t          arate;
static bool              apaused = true;

static void audio_sink(const int16_t *frames, int n, uint32_t rate)
{
    if (rate != arate) {                     /* track changed sample rate */
        if (adev) SDL_CloseAudioDevice(adev);
        SDL_AudioSpec want = { .freq = (int)rate, .format = AUDIO_S16SYS,
                               .channels = 2, .samples = 1024 };
        adev = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
        if (!adev) fprintf(stderr, "[sim] no audio: %s\n", SDL_GetError());
        arate = rate;
        apaused = true;
    }
    if (!adev) return;
    uint32_t queued = SDL_GetQueuedAudioSize(adev);
    if (queued > rate * 4 / 2) return;       /* >500 ms backlog: drop */
    SDL_QueueAudio(adev, frames, (uint32_t)n * 4);
    if (apaused && queued + (uint32_t)n * 4 >= rate * 4 / 10) {
        SDL_PauseAudioDevice(adev, 0);       /* start after 100 ms prebuffer */
        apaused = false;
    }
}

static void audio_poll(void)
{
    if (adev && !apaused && SDL_GetQueuedAudioSize(adev) == 0) {
        SDL_PauseAudioDevice(adev, 1);       /* underrun: rebuild the buffer */
        apaused = true;
    }
}

/* ---------------- click wheel ---------------- */
static uint8_t  buttons, pos;
static bool     touched;
static uint32_t last_scroll;

static void send(void) { sim_wheel_push(hal_millis(), buttons, touched, pos); }

static void scroll(int dir)
{
    if (!touched) { touched = true; send(); }
    pos = (uint8_t)((pos + WHEEL_POSITIONS + dir * WHEEL_UNITS_PER_STEP) % WHEEL_POSITIONS);
    send();
    last_scroll = hal_millis();
}

static uint8_t key_button(SDL_Keycode k)
{
    switch (k) {
    case SDLK_RETURN: case SDLK_KP_ENTER:                   return BTN_SELECT;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_m:     return BTN_MENU;
    case SDLK_SPACE:  case SDLK_p:                          return BTN_PLAY;
    case SDLK_LEFT:                                         return BTN_PREV;
    case SDLK_RIGHT:                                        return BTN_NEXT;
    default:                                                return 0;
    }
}

static void screenshot(const char *dir)
{
    static int n;
    char path[600];
    struct stat st;
    do snprintf(path, sizeof path, "%s/shot-%03d.ppm", dir, n++);
    while (!stat(path, &st));
    sim_screenshot(path);
    printf("[sim] %s\n", path);
}

static void handle(const SDL_Event *e, const char *shot_dir)
{
    switch (e->type) {
    case SDL_QUIT:
        quit = true;
        break;
    case SDL_MOUSEWHEEL: {
        int y = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.y : e->wheel.y;
        for (int i = 0; i < abs(y); i++) scroll(y > 0 ? -1 : 1);
        break;
    }
    case SDL_KEYDOWN: {
        SDL_Keycode k = e->key.keysym.sym;
        /* Scrolling uses key repeat, which also drives wheel acceleration. */
        if (k == SDLK_DOWN || k == SDLK_j) { scroll(1);  break; }
        if (k == SDLK_UP   || k == SDLK_k) { scroll(-1); break; }
        if (e->key.repeat) break;
        uint8_t b = key_button(k);
        if (b) { buttons |= b; send(); break; }
        if (k == SDLK_h) { sim_set_hold(!hal_hold_switch()); set_title(); }
        else if (k == SDLK_s || k == SDLK_F12) screenshot(shot_dir);
#ifndef __EMSCRIPTEN__
        else if (k == SDLK_q) quit = true;   /* a web page has nothing to quit to */
#endif
        break;
    }
    case SDL_KEYUP: {
        uint8_t b = key_button(e->key.keysym.sym);
        if (b && (buttons & b)) { buttons &= (uint8_t)~b; send(); }
        break;
    }
    case SDL_WINDOWEVENT:
        if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST && buttons) {
            buttons = 0;                     /* don't leave a button stuck */
            send();
        }
        break;
    }
}

#ifdef __EMSCRIPTEN__
/* Browser build: the page's on-screen click wheel calls these. The main
 * loop is suspended in SDL_Delay (Asyncify) when they run. */
EMSCRIPTEN_KEEPALIVE void web_button(int b, int down)
{
    if (down) buttons |= (uint8_t)b;
    else      buttons &= (uint8_t)~b;
    send();
}
EMSCRIPTEN_KEEPALIVE void web_scroll(int dir) { scroll(dir > 0 ? 1 : -1); }
EMSCRIPTEN_KEEPALIVE int  web_hold(void)
{
    sim_set_hold(!hal_hold_switch());
    set_title();
    return hal_hold_switch();
}
#endif

int main(int argc, char **argv)
{
    int scale = 2, opt;
    bool mute = false;
    while ((opt = getopt(argc, argv, "s:mh")) != -1) {
        if (opt == 's') scale = atoi(optarg) > 0 ? atoi(optarg) : 1;
        else if (opt == 'm') mute = true;
        else {
            fprintf(stderr, "usage: %s [-s scale] [-m] <card_dir|image> [shot_dir]\n\n%s",
                    argv[0], help);
            return 2;
        }
    }
    if (optind >= argc) {
        fprintf(stderr, "usage: %s [-s scale] [-m] <card_dir|image> [shot_dir]\n", argv[0]);
        return 2;
    }
    sim_root = argv[optind];
#ifdef SIM_FATFS
    { extern const char *image_path; image_path = argv[optind]; }
#endif
    const char *shot_dir = optind + 1 < argc ? argv[optind + 1] : ".";
    mkdir(shot_dir, 0755);

    if (SDL_Init(SDL_INIT_VIDEO | (mute ? 0 : SDL_INIT_AUDIO))) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");   /* crisp pixels */
    win = SDL_CreateWindow("", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           LCD_W * scale + 2 * BORDER, LCD_H * scale + 2 * BORDER,
                           SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL window: %s\n", SDL_GetError());
        return 1;
    }
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) {
        fprintf(stderr, "SDL renderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_RenderSetLogicalSize(ren, LCD_W, LCD_H);
    SDL_RenderSetIntegerScale(ren, SDL_TRUE);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING,
                            LCD_W, LCD_H);
    set_title();
    fputs(help, stdout);

    sim_lcd_hook = lcd_hook;
    sim_delay_hook = delay_hook;
    if (!mute) sim_audio_sink = audio_sink;
    player_init();
    audio_init();
    app_init();                              /* may scan the library */

    uint32_t wall0 = SDL_GetTicks(), v0 = hal_millis();
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) handle(&e, shot_dir);

        if (touched && hal_millis() - last_scroll > TOUCH_IDLE) {
            touched = false;                 /* finger lifted */
            send();
        }

        /* Run the core until the virtual clock catches up with real time. */
        uint32_t target = v0 + (SDL_GetTicks() - wall0);
        int budget = MAX_CATCHUP / TICK;
        while ((int32_t)(target - hal_millis()) > 0 && budget-- > 0) {
            sim_step(TICK);
            app_tick();
        }
        if (budget <= 0) {                   /* fell behind: don't spiral */
            wall0 = SDL_GetTicks();
            v0 = hal_millis();
        }
        audio_poll();
        present();
        SDL_Delay(4);
    }
    SDL_Quit();
    return 0;
}
