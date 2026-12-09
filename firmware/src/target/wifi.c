/* Wi-Fi with the RM2's CYW43439 (the same radio as Bluetooth), station
 * mode, over lwIP's raw API:
 *   - scanning, joining and leaving networks (Settings > Wi-Fi);
 *   - Wi-Fi Sync's web server (websync.h) on port 80, with mDNS so the
 *     player answers to WIFI_HOSTNAME.local;
 *   - blocking TCP client connections and SSDP for DLNA (net_* in hal.h).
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
#include "diag.h"
#include "hal.h"
#include "lwip/apps/mdns.h"
#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "pico/time.h"
#include <stdlib.h>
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
static bool            enabled, joined, serving, mdns_on, want_serve;
static char            cur_ssid[33];

/* Power saving: the radio sleeps between beacons (CYW43_DEFAULT_PM) unless
 * the web server is up or a client connection is open; then it stays awake
 * for throughput. It goes back to sleep 5 s after the last one closes, so a
 * burst of short DLNA requests doesn't keep switching modes. */
static int             net_open;         /* client connections; lwIP lock */
static bool            fast_pm;
static uint32_t        idle_since;

static void radio_fast(bool on)
{
    if (on == fast_pm) return;
    fast_pm = on;
    cyw43_wifi_pm(&cyw43_state, on ? CYW43_PERFORMANCE_PM : CYW43_DEFAULT_PM);
}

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

/* ---- networks ---- */

typedef struct { char ssid[33]; int16_t rssi; bool secure; } net_t;
static net_t nets[WIFI_MAX_NETWORKS];
static int   net_count;

/* Background context: keep each name once, strongest first. */
static int on_scan(void *env, const cyw43_ev_scan_result_t *r)
{
    (void)env;
    if (!r || !r->ssid_len || r->ssid_len > 32) return 0;
    char name[33];
    memcpy(name, r->ssid, r->ssid_len);
    name[r->ssid_len] = 0;
    for (int i = 0; i < net_count; i++) {
        if (strcmp(nets[i].ssid, name)) continue;
        if (r->rssi <= nets[i].rssi) return 0;      /* weaker access point */
        memmove(&nets[i], &nets[i + 1], (size_t)(net_count - i - 1) * sizeof nets[0]);
        net_count--;
        break;
    }
    if (net_count == WIFI_MAX_NETWORKS) {
        if (r->rssi <= nets[net_count - 1].rssi) return 0;
        net_count--;
    }
    int at = net_count;
    while (at > 0 && nets[at - 1].rssi < r->rssi) at--;
    memmove(&nets[at + 1], &nets[at], (size_t)(net_count - at) * sizeof nets[0]);
    strcpy(nets[at].ssid, name);
    nets[at].rssi = r->rssi;
    nets[at].secure = r->auth_mode != 0;
    net_count++;
    return 0;
}

/* ---- hal.h: Wi-Fi ---- */

bool wifi_available(void) { return bt_radio_ok(); }

void wifi_enable(bool on)
{
    if (!bt_radio_ok() || on == enabled) return;
    if (on) {
        cyw43_arch_enable_sta_mode();
        fast_pm = true;                 /* the driver starts awake */
        radio_fast(false);
        netif_set_hostname(sta(), WIFI_HOSTNAME);
        enabled = true;
    } else {
        wifi_leave();
        cyw43_arch_disable_sta_mode();
        enabled = false;
        net_count = 0;
    }
}

void wifi_scan(void)
{
    if (!enabled || cyw43_wifi_scan_active(&cyw43_state)) return;
    cyw43_arch_lwip_begin();
    net_count = 0;
    cyw43_arch_lwip_end();
    cyw43_wifi_scan_options_t opts = { 0 };
    cyw43_wifi_scan(&cyw43_state, &opts, NULL, on_scan);
}

bool wifi_scanning(void) { return enabled && cyw43_wifi_scan_active(&cyw43_state); }
int  wifi_network_count(void) { return enabled ? net_count : 0; }

bool wifi_network(int i, char *ssid, int n, int *rssi, bool *secure)
{
    if (i < 0 || i >= wifi_network_count()) return false;
    cyw43_arch_lwip_begin();
    net_t e = nets[i];
    cyw43_arch_lwip_end();
    snprintf(ssid, (size_t)n, "%s", e.ssid);
    if (rssi) *rssi = e.rssi;
    if (secure) *secure = e.secure;
    return true;
}

void wifi_join(const char *ssid, const char *pass)
{
    if (!enabled) return;
    wifi_leave();
    snprintf(cur_ssid, sizeof cur_ssid, "%s", ssid);
    joined = cyw43_arch_wifi_connect_async(ssid, pass[0] ? pass : NULL,
                                           pass[0] ? CYW43_AUTH_WPA2_MIXED_PSK
                                                   : CYW43_AUTH_OPEN) == 0;
}

void wifi_leave(void)
{
    if (serving) server_stop();
    if (joined) cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    joined = false;
}

wifi_state_t wifi_state(void)
{
    if (!bt_radio_ok()) return WIFI_OFF;
    if (!enabled) return WIFI_OFF;
    if (!joined) return WIFI_IDLE;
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
    if (wifi_state() != WIFI_READY) { if (n) buf[0] = 0; return; }
    cyw43_arch_lwip_begin();
    char ip[16];
    snprintf(ip, sizeof ip, "%s", ip4addr_ntoa(netif_ip4_addr(sta())));
    cyw43_arch_lwip_end();
    snprintf(buf, (size_t)n, "%s", ip);
}

void wifi_serve(bool on) { want_serve = on; if (!on && serving) server_stop(); }

void wifi_task(void)
{
    if (!enabled) return;
    bool up = want_serve && wifi_state() == WIFI_READY;
    if (up && !serving) server_start();
    else if (!up && serving) server_stop();
    uint32_t now = to_ms_since_boot(get_absolute_time());
    cyw43_arch_lwip_begin();
    if (serving || net_open) {
        radio_fast(true);
        idle_since = now;
    } else if (fast_pm && now - idle_since > 5000) {
        radio_fast(false);
    }
    cyw43_arch_lwip_end();
    for (int i = 0; i < WS_MAX_CONN; i++)
        if (conns[i].used) conn_service(&conns[i]);
}

/* ---- hal.h: TCP client ----
 * Received data goes into a ring buffer in the receive callback (background
 * context) and is acknowledged as it is copied, so the window stays open
 * while the ring has room. What doesn't fit waits as a pbuf chain. */

struct net_conn {
    struct tcp_pcb *pcb;
    volatile bool   connected, closed, failed;
    struct pbuf    *pend;           /* received, not yet in the ring */
    uint16_t        pend_off;
    uint8_t        *ring;
    uint32_t        size, head, tail;   /* head - tail = bytes held */
    bool            counted;            /* in net_open                */
};

/* Moves what fits from the pending chain into the ring. Lock held. */
static void cl_drain(net_conn *c)
{
    uint32_t moved = 0;
    while (c->pend) {
        uint32_t room = c->size - (c->head - c->tail);
        if (!room) break;
        struct pbuf *p = c->pend;
        uint32_t k = p->len - c->pend_off;
        if (k > room) k = room;
        for (uint32_t i = 0; i < k; i++)
            c->ring[(c->head + i) % c->size] = ((uint8_t *)p->payload)[c->pend_off + i];
        c->head += k;
        c->pend_off += (uint16_t)k;
        moved += k;
        if (c->pend_off == p->len) {
            c->pend = p->next;
            if (c->pend) pbuf_ref(c->pend);
            pbuf_free(p);
            c->pend_off = 0;
        }
    }
    if (moved && c->pcb) tcp_recved(c->pcb, (u16_t)moved);
}

static err_t cl_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    net_conn *c = arg;
    (void)pcb; (void)err;
    if (!p) { c->closed = true; return ERR_OK; }
    if (c->pend) pbuf_cat(c->pend, p);
    else { c->pend = p; c->pend_off = 0; }
    cl_drain(c);
    return ERR_OK;
}

static void cl_err(void *arg, err_t err)
{
    net_conn *c = arg;
    (void)err;
    c->pcb = NULL;
    c->failed = c->closed = true;
}

static err_t cl_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    net_conn *c = arg;
    (void)pcb;
    if (err == ERR_OK) c->connected = true; else c->failed = true;
    return ERR_OK;
}

typedef struct { volatile int state; ip_addr_t ip; } dns_wait_t;   /* 0 wait, 1 ok, -1 fail */
static void on_dns(const char *name, const ip_addr_t *ip, void *arg)
{
    dns_wait_t *w = arg;
    (void)name;
    if (ip) { w->ip = *ip; w->state = 1; } else w->state = -1;
}

static bool resolve(const char *host, ip_addr_t *ip)
{
    if (ipaddr_aton(host, ip)) return true;     /* DLNA servers: addresses */
    /* lwIP can't cancel a lookup, so the record its callback writes to is
     * on the heap, and left there if the answer is late. */
    dns_wait_t *w = calloc(1, sizeof *w);
    if (!w) return false;
    cyw43_arch_lwip_begin();
    err_t e = dns_gethostbyname(host, &w->ip, on_dns, w);
    cyw43_arch_lwip_end();
    if (e == ERR_OK) w->state = 1;
    else if (e != ERR_INPROGRESS) w->state = -1;
    absolute_time_t until = make_timeout_time_ms(5000);
    while (!w->state && !time_reached(until)) { diag_beat(); sleep_ms(2); }
    if (!w->state) return false;                /* late: w stays allocated */
    bool ok = w->state == 1;
    if (ok) *ip = w->ip;
    free(w);
    return ok;
}

net_conn *net_connect(const char *host, uint16_t port, int rx_buffer)
{
    if (wifi_state() != WIFI_READY) return NULL;
    ip_addr_t ip;
    if (!resolve(host, &ip)) return NULL;
    net_conn *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->size = rx_buffer < 2048 ? 2048 : (uint32_t)rx_buffer;
    if (!(c->ring = malloc(c->size))) { free(c); return NULL; }
    cyw43_arch_lwip_begin();
    c->pcb = tcp_new_ip_type(IP_GET_TYPE(&ip));
    if (c->pcb) {
        tcp_arg(c->pcb, c);
        tcp_recv(c->pcb, cl_recv);
        tcp_err(c->pcb, cl_err);
        if (tcp_connect(c->pcb, &ip, port, cl_connected) != ERR_OK) c->failed = true;
    }
    cyw43_arch_lwip_end();
    if (!c->pcb) { free(c->ring); free(c); return NULL; }
    absolute_time_t until = make_timeout_time_ms(5000);
    while (!c->connected && !c->failed && !time_reached(until)) { diag_beat(); sleep_ms(1); }
    if (!c->connected) { net_close(c); return NULL; }
    cyw43_arch_lwip_begin();                 /* the lock both cores share */
    if (net_open++ == 0) radio_fast(true);   /* wifi_task() puts it back */
    c->counted = true;
    cyw43_arch_lwip_end();
    return c;
}

bool net_write(net_conn *c, const void *data, int len)
{
    const uint8_t *d = data;
    absolute_time_t until = make_timeout_time_ms(5000);
    while (len > 0) {
        if (c->failed || time_reached(until)) return false;
        cyw43_arch_lwip_begin();
        int room = c->pcb ? tcp_sndbuf(c->pcb) : 0, k = len < room ? len : room;
        if (k > 0 && tcp_write(c->pcb, d, (u16_t)k, TCP_WRITE_FLAG_COPY) == ERR_OK) {
            tcp_output(c->pcb);
            d += k;
            len -= k;
        }
        cyw43_arch_lwip_end();
        if (len > 0) { diag_beat(); sleep_ms(1); }
    }
    return true;
}

int net_read(net_conn *c, void *buf, int len, uint32_t timeout_ms)
{
    absolute_time_t until = make_timeout_time_ms(timeout_ms);
    for (;;) {
        cyw43_arch_lwip_begin();
        uint32_t have = c->head - c->tail;
        if (have) {
            uint32_t k = have < (uint32_t)len ? have : (uint32_t)len;
            for (uint32_t i = 0; i < k; i++) ((uint8_t *)buf)[i] = c->ring[(c->tail + i) % c->size];
            c->tail += k;
            cl_drain(c);
            cyw43_arch_lwip_end();
            return (int)k;
        }
        bool done = c->closed && !c->pend, bad = c->failed;
        cyw43_arch_lwip_end();
        if (done) return bad ? -1 : 0;
        if (time_reached(until)) return -1;
        diag_beat();
        sleep_ms(1);
    }
}

void net_close(net_conn *c)
{
    if (!c) return;
    cyw43_arch_lwip_begin();
    if (c->pcb) {
        tcp_arg(c->pcb, NULL);
        tcp_recv(c->pcb, NULL);
        tcp_err(c->pcb, NULL);
        if (tcp_close(c->pcb) != ERR_OK) tcp_abort(c->pcb);
    }
    if (c->pend) pbuf_free(c->pend);
    if (c->counted) net_open--;
    cyw43_arch_lwip_end();
    free(c->ring);
    free(c);
}

/* ---- hal.h: SSDP ---- */

#define SSDP_SLOTS 6
#define SSDP_LEN   640
typedef struct { volatile int n; char msg[SSDP_SLOTS][SSDP_LEN]; int len[SSDP_SLOTS]; } ssdp_q_t;

static void on_udp(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    ssdp_q_t *q = arg;
    (void)pcb; (void)addr; (void)port;
    if (q->n < SSDP_SLOTS) {
        int k = p->tot_len < SSDP_LEN - 1 ? p->tot_len : SSDP_LEN - 1;
        pbuf_copy_partial(p, q->msg[q->n], (u16_t)k, 0);
        q->msg[q->n][k] = 0;
        q->len[q->n] = k;
        q->n++;
    }
    pbuf_free(p);
}

void net_ssdp(const char *msg, uint32_t ms,
              void (*found)(const char *reply, int len, void *arg), void *arg)
{
    if (wifi_state() != WIFI_READY) return;
    ssdp_q_t *q = calloc(1, sizeof *q);
    if (!q) return;
    ip_addr_t group;
    IP_ADDR4(&group, 239, 255, 255, 250);
    cyw43_arch_lwip_begin();
    struct udp_pcb *u = udp_new_ip_type(IPADDR_TYPE_V4);
    if (u) {
        udp_bind(u, IP_ANY_TYPE, 0);
        udp_recv(u, on_udp, q);
    }
    cyw43_arch_lwip_end();
    if (!u) { free(q); return; }
    int taken = 0;
    for (int round = 0; round < 2; round++) {   /* UDP: say it twice */
        cyw43_arch_lwip_begin();
        struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)strlen(msg), PBUF_RAM);
        if (p) {
            memcpy(p->payload, msg, strlen(msg));
            udp_sendto(u, p, &group, 1900);
            pbuf_free(p);
        }
        cyw43_arch_lwip_end();
        absolute_time_t until = make_timeout_time_ms(round ? ms : 300);
        while (!time_reached(until)) {
            while (taken < q->n) { found(q->msg[taken], q->len[taken], arg); taken++; }
            diag_beat();
            sleep_ms(10);
        }
    }
    cyw43_arch_lwip_begin();
    udp_remove(u);
    cyw43_arch_lwip_end();
    while (taken < q->n) { found(q->msg[taken], q->len[taken], arg); taken++; }
    free(q);
}
