/* Hardware abstraction layer. The portable core (src/core) only talks to the
 * hardware through these functions. Implementations:
 *   src/target/   - Pimoroni Pico LiPo 2 XL W (RP2350B + RM2 radio)
 *   sim/sim_hal.c - desktop simulator                                       */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* ---- time ---- */
uint32_t hal_millis(void);
void     hal_delay_ms(uint32_t ms);
void     hal_dmb(void);                 /* memory barrier for cross-core data */
void     hal_player_yield(void);        /* UI waiting on the player: target
                                           spins, simulator runs player_task */

/* ---- display: pushes rows [y0, y1) of gfx_fb to the panel ---- */
void lcd_init(void);
void lcd_update(int y0, int y1);
void lcd_backlight(int percent);        /* 0 = off                           */
void lcd_sleep(bool sleep);

/* ---- click wheel ---- */
typedef struct {
    uint8_t buttons;                    /* BTN_* bitmask (input.h)            */
    bool    touched;
    uint8_t pos;                        /* 0..WHEEL_POSITIONS-1 when touched  */
} wheel_raw_t;
bool wheel_poll(wheel_raw_t *out);      /* true if a new packet arrived       */
bool hal_hold_switch(void);             /* true = HOLD engaged                */
void hal_click(void);                   /* short piezo tick                   */

/* ---- power ---- */
int  hal_battery_mv(void);
int  hal_battery_pct(void);              /* measured state of charge, 0..100;
                                           -1 if unknown (UI uses the voltage) */
bool hal_charging(void);
bool hal_usb_present(void);
void hal_reboot(bool bootloader);       /* restart, into the RP2350's USB
                                           bootloader (UF2 drive) or the
                                           firmware; returns only in the sim  */
void hal_power_off(void);               /* deep sleep until the wheel is
                                           touched; the target reboots on
                                           wake and never returns             */
void hal_audio_amp(bool on);            /* headphone output on (else muted)   */

/* ---- audio output (stereo interleaved int16) ---- */
void     audio_init(void);
void     audio_set_rate(uint32_t hz);   /* call only when queue is empty      */
int16_t *audio_buffer_get(void);        /* NULL if no free buffer             */
int      audio_buffer_frames(void);     /* max frames to write into a buffer
                                           at the current rate                */
void     audio_buffer_put(int16_t *buf, int frames);
int      audio_queued_frames(void);
void     audio_flush(void);             /* drop everything queued             */
void     audio_pause(bool pause);

/* ---- Bluetooth audio (A2DP source) ----------------------------------------
 * Implemented by src/target/bt_a2dp.c (CYW43439 radio in the board's RM2
 * module) and by the simulator. If the radio fails to start,
 * bt_available() returns false, which hides the Bluetooth menu. While a headset is streaming, audio goes to it instead
 * of the DAC. All calls are from the UI context.                         */
typedef enum { BT_OFF, BT_IDLE, BT_CONNECTING, BT_CONNECTED } bt_state_t;
#define BT_MAX_DEVICES 8
bool       bt_available(void);
void       bt_enable(bool on);                 /* radio on/off             */
bt_state_t bt_state(void);
bool       bt_scanning(void);
void       bt_scan(void);                      /* ~10 s inquiry            */
int        bt_device_count(void);              /* found + connected        */
bool       bt_device(int i, char *name, int name_len, uint8_t addr[6]);
void       bt_connect(const uint8_t addr[6]);  /* pairs if needed          */
void       bt_disconnect(void);
bool       bt_connected_addr(uint8_t addr[6]); /* connecting or connected */

/* AVRCP remote control, while connected. Volumes are 0..VOLUME_STEPS. */
typedef enum {
    BT_CMD_NONE, BT_CMD_PLAY, BT_CMD_PAUSE, BT_CMD_STOP, BT_CMD_NEXT,
    BT_CMD_PREV, BT_CMD_FFWD, BT_CMD_REWIND, BT_CMD_VOL_UP, BT_CMD_VOL_DOWN,
} bt_cmd_t;
bt_cmd_t   bt_command(void);                   /* next headset button press */
bool       bt_abs_volume(void);                /* headset sets the volume  */
void       bt_set_volume(int v);               /* sent if bt_abs_volume()  */
int        bt_headset_volume(void);            /* changed on the headset
                                                  since last call, or -1   */
void       bt_now_playing(uint32_t track_seq, const char *title,
                          const char *artist, const char *album,
                          uint32_t track_no, uint32_t tracks, uint32_t len_ms);
void       bt_play_status(int pstate, uint32_t pos_ms); /* pstate_t        */

/* ---- Wi-Fi ----------------------------------------------------------------
 * The same radio as Bluetooth (the RM2's CYW43439), station mode only.
 * Implemented by src/target/wifi.c (lwIP) and by the simulator. UI context
 * only, except the net_* calls below.                                    */
typedef enum { WIFI_OFF, WIFI_IDLE, WIFI_JOINING, WIFI_READY, WIFI_NO_NET,
               WIFI_BAD_PASS, WIFI_FAILED } wifi_state_t;
#define WIFI_MAX_NETWORKS 12
bool         wifi_available(void);
void         wifi_enable(bool on);              /* radio on (IDLE) or OFF   */
void         wifi_scan(void);                   /* takes a few seconds      */
bool         wifi_scanning(void);
int          wifi_network_count(void);          /* from the last scan       */
bool         wifi_network(int i, char *ssid, int n, int *rssi, bool *secure);
                                                /* strongest first          */
void         wifi_join(const char *ssid, const char *pass);  /* "" = open   */
void         wifi_leave(void);
wifi_state_t wifi_state(void);
void         wifi_address(char *buf, int n);    /* "192.168.1.23", or ""    */
void         wifi_serve(bool on);               /* Wi-Fi Sync's web server
                                                   (websync.h), port 80     */
void         wifi_task(void);                   /* from the UI loop         */

/* ---- TCP and SSDP over Wi-Fi, for http.c and dlna.c --------------------
 * Blocking; callable from either core (the player streams on core 1).    */
typedef struct net_conn net_conn;
net_conn *net_connect(const char *host, uint16_t port, int rx_buffer);
                                        /* rx_buffer: bytes read ahead; NULL
                                           if it can't connect              */
bool      net_write(net_conn *c, const void *data, int len);
int       net_read(net_conn *c, void *buf, int len, uint32_t timeout_ms);
                                        /* > 0 bytes, 0 = closed by the
                                           peer, -1 = error or timeout      */
void      net_close(net_conn *c);
/* Sends msg (an SSDP M-SEARCH) to 239.255.255.250:1900 and passes every
 * reply to found() until ms milliseconds have passed.                    */
void      net_ssdp(const char *msg, uint32_t ms,
                   void (*found)(const char *reply, int len, void *arg), void *arg);

/* ---- Firmware updates over Wi-Fi (fwupdate.c) --------------------------
 * The target writes the partition that isn't running (src/target/
 * fwflash.c); the simulator keeps it in memory. UI context only.       */
#define FWFLASH_SECTOR 4096
uint32_t fwflash_capacity(void);      /* bytes the spare partition holds; 0
                                         without a partition table (pt.uf2) */
bool     fwflash_write(uint32_t offset, const uint8_t *sector);
                                      /* erase + program FWFLASH_SECTOR bytes
                                         at offset into the spare partition */
bool     fwflash_read(uint32_t offset, void *buf, int len);
void     fwflash_boot(void);          /* restart into it, on trial; the
                                         target never returns              */
bool     hal_firmware_confirm(void);  /* once the player is up: true if this
                                         start followed an update or a switch
                                         (fwflash_boot), now made permanent */
/* The previous firmware, kept in the spare partition. Retiring it makes it
 * unbootable but restorable (its first sector is stashed, then erased);
 * restoring it and calling fwflash_boot() switches back to it. Writing
 * sector 0 of the spare partition forgets it.                          */
bool     fwflash_retire(const char *version);
bool     fwflash_previous(char *version, int n);  /* true if restorable   */
bool     fwflash_restore(void);

/* ---- USB disk mode (target only; the simulator reports no host) ---- */
bool usb_host_connected(void);          /* enumerated by a computer           */
void usb_disk_enable(bool on);          /* expose the card (FatFs unmounted!) */
bool usb_disk_ejected(void);            /* host issued eject                  */
bool usb_disk_written(void);            /* host wrote since last enable       */
void usb_task(void);
enum { USB_REBOOT_NONE, USB_REBOOT_BOOTLOADER, USB_REBOOT_FIRMWARE,
       USB_REBOOT_NEW_FIRMWARE };       /* a checked image was copied to the
                                           RIPOD-FW drive: fwflash_boot()    */
int  usb_reboot_request(void);          /* from picotool, then cleared        */
