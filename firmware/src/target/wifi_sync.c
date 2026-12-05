/* Wi-Fi for Wi-Fi Sync: joins a network with the RM2's CYW43439 (the same
 * radio as Bluetooth) and runs websync.h on port 80 over lwIP's raw TCP
 * API, with mDNS so the player answers to WIFI_HOSTNAME.local.
 *
 * lwIP runs in the CYW43 background context (a low-priority interrupt on
 * core 0, shared with BTstack). Its callbacks only queue received pbufs
 * and note errors; wifi_task(), from the UI loop, hands the data to
 * websync (which writes to the card) and sends replies, taking the lwIP
 * lock only around lwIP calls. A connection's data is acknowledged with
 * tcp_recved() only once it has been written, so the TCP window throttles
 * the sender to the card's speed. */
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "hal.h"
#include "lwip/apps/mdns.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "pico/cyw43_arch.h"
#include "target.h"
#include "websync.h"

typedef struct {
    bool            used;
    struct tcp_pcb *pcb;            /* NULL once lwIP has freed it      */
    struct pbuf    *rx;             /* received, not yet given to ws    */
    bool            peer_closed;
    ws_conn        *ws;
} conn_t;

static conn_t          conns[WS_MAX_CONN];
static struct tcp_pcb *listener;
static bool            started, serving, mdns_on;

static struct netif *sta(void) { return &cyw43_state.netif[CYW43_ITF_STA]; }

/* ---- lwIP callbacks (background context, lock held) ---- */

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    conn_t *c = arg;
    (void)pcb; (void)err;
    if (!p) { c->peer_closed = true; return ERR_OK; }
    if (c->rx) pbuf_cat(c->rx, p);
    else c->rx = p;
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    conn_t *c = arg;
    (void)err;
    c->pcb = NULL;                  /* already freed by lwIP */
    c->peer_closed = true;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    for (int i = 0; i < WS_MAX_CONN; i++) {
        conn_t *c = &conns[i];
        if (c->used) continue;
        ws_conn *ws = ws_open();
        if (!ws) break;
        memset(c, 0, sizeof *c);
        c->used = true;
        c->pcb = pcb;
        c->ws = ws;
        tcp_arg(pcb, c);
        tcp_recv(pcb, on_recv);
        tcp_err(pcb, on_err);
        return ERR_OK;
    }
    tcp_abort(pcb);                 /* all connections in use */
    return ERR_ABRT;
}

/* ---- server ---- */

static void detach(conn_t *c, bool graceful)       /* lock held */
{
    if (c->pcb) {
        tcp_arg(c->pcb, NULL);
        tcp_recv(c->pcb, NULL);
        tcp_err(c->pcb, NULL);
        if (!graceful || tcp_close(c->pcb) != ERR_OK) tcp_abort(c->pcb);
        c->pcb = NULL;
    }
    if (c->rx) { pbuf_free(c->rx); c->rx = NULL; }
}

static void conn_end(conn_t *c, bool graceful)
{
    cyw43_arch_lwip_begin();
    detach(c, graceful);
    cyw43_arch_lwip_end();
    ws_close(c->ws);                /* deletes an unfinished upload */
    c->used = false;
}

static void server_start(void)
{
    cyw43_arch_lwip_begin();
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
    if (pcb && tcp_bind(pcb, IP_ANY_TYPE, 80) == ERR_OK) {
        listener = tcp_listen_with_backlog(pcb, WS_MAX_CONN);
        if (listener) tcp_accept(listener, on_accept);
    } else if (pcb) {
        tcp_close(pcb);
    }
    static bool mdns_init;
    if (!mdns_init) { mdns_resp_init(); mdns_init = true; }
    mdns_on = mdns_resp_add_netif(sta(), WIFI_HOSTNAME) == ERR_OK;
    cyw43_arch_lwip_end();
    serving = true;
}

static void server_stop(void)
{
    for (int i = 0; i < WS_MAX_CONN; i++)
        if (conns[i].used) conn_end(&conns[i], false);
    cyw43_arch_lwip_begin();
    if (listener) { tcp_close(listener); listener = NULL; }
    if (mdns_on) { mdns_resp_remove_netif(sta()); mdns_on = false; }
    cyw43_arch_lwip_end();
    serving = false;
}

/* Hands received data to websync, then sends what it has to say. */
static void conn_service(conn_t *c)
{
    cyw43_arch_lwip_begin();
    struct pbuf *p = c->rx;
    c->rx = NULL;
    cyw43_arch_lwip_end();

    if (p) {
        for (struct pbuf *q = p; q; q = q->next) ws_input(c->ws, q->payload, q->len);
        cyw43_arch_lwip_begin();
        if (c->pcb) tcp_recved(c->pcb, p->tot_len);
        pbuf_free(p);
        cyw43_arch_lwip_end();
    }

    cyw43_arch_lwip_begin();
    const uint8_t *d;
    int n;
    bool wrote = false;
    while (c->pcb && (n = ws_output(c->ws, &d)) > 0) {
        int room = tcp_sndbuf(c->pcb);
        if (n > room) n = room;
        if (n <= 0 || tcp_write(c->pcb, d, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
        ws_sent(c->ws, n);
        wrote = true;
    }
    if (wrote && c->pcb) tcp_output(c->pcb);
    bool gone = !c->pcb;
    cyw43_arch_lwip_end();

    if (ws_finished(c->ws)) conn_end(c, true);      /* replies end with a close */
    else if (gone || c->peer_closed) conn_end(c, false);
}

/* ---- hal.h ---- */

bool wifi_available(void) { return bt_radio_ok(); }

void wifi_start(const char *ssid, const char *pass)
{
    if (!bt_radio_ok() || started) return;
    cyw43_arch_enable_sta_mode();
    cyw43_wifi_pm(&cyw43_state, CYW43_PERFORMANCE_PM);
    netif_set_hostname(sta(), WIFI_HOSTNAME);
    started = cyw43_arch_wifi_connect_async(ssid, pass[0] ? pass : NULL,
                                            pass[0] ? CYW43_AUTH_WPA2_MIXED_PSK
                                                    : CYW43_AUTH_OPEN) == 0;
    if (!started) cyw43_arch_disable_sta_mode();
}

void wifi_stop(void)
{
    if (serving) server_stop();
    if (started) cyw43_arch_disable_sta_mode();
    started = false;
}

wifi_state_t wifi_state(void)
{
    if (!bt_radio_ok()) return WIFI_FAILED;
    if (!started) return WIFI_OFF;
    switch (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA)) {
    case CYW43_LINK_UP:      return WIFI_READY;
    case CYW43_LINK_NONET:   return WIFI_NO_NET;
    case CYW43_LINK_BADAUTH: return WIFI_BAD_PASS;
    case CYW43_LINK_FAIL:    return WIFI_FAILED;
    default:                 return WIFI_JOINING;
    }
}

void wifi_address(char *buf, int n)
{
    cyw43_arch_lwip_begin();
    const char *ip = ip4addr_ntoa(netif_ip4_addr(sta()));
    cyw43_arch_lwip_end();
    snprintf(buf, (size_t)n, "%s", started ? ip : "");
}

void wifi_task(void)
{
    if (!started) return;
    bool up = wifi_state() == WIFI_READY;
    if (up && !serving) server_start();
    else if (!up && serving) server_stop();
    for (int i = 0; i < WS_MAX_CONN; i++)
        if (conns[i].used) conn_service(&conns[i]);
}
