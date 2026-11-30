/* Bluetooth stubs for targets without a Classic Bluetooth radio (RP2350
 * without CYW43, ESP32-S3). bt_available() is false, so the UI hides the
 * Bluetooth menu and the rest is never called. */
#include "hal.h"

bool       bt_available(void)                          { return false; }
void       bt_enable(bool on)                          { (void)on; }
bt_state_t bt_state(void)                              { return BT_OFF; }
bool       bt_scanning(void)                           { return false; }
void       bt_scan(void)                               {}
int        bt_device_count(void)                       { return 0; }
bool       bt_device(int i, char *n, int nl, uint8_t a[6]) { (void)i; (void)n; (void)nl; (void)a; return false; }
void       bt_connect(const uint8_t addr[6])           { (void)addr; }
void       bt_disconnect(void)                         {}
bool       bt_connected_addr(uint8_t addr[6])          { (void)addr; return false; }
bt_cmd_t   bt_command(void)                            { return BT_CMD_NONE; }
bool       bt_abs_volume(void)                         { return false; }
void       bt_set_volume(int v)                        { (void)v; }
int        bt_headset_volume(void)                     { return -1; }
void       bt_now_playing(uint32_t s, const char *t, const char *ar, const char *al,
                          uint32_t n, uint32_t c, uint32_t l)
{ (void)s; (void)t; (void)ar; (void)al; (void)n; (void)c; (void)l; }
void       bt_play_status(int st, uint32_t pos)        { (void)st; (void)pos; }
