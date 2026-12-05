/* Wi-Fi Sync web server, HTTP side (see websync.h). Small and strict: one
 * request per connection, uploads as a raw PUT body (no multipart), and
 * only file names that are safe on FAT/exFAT, under WIFI_MUSIC_DIR.
 *
 * Uploads are written in WS_WBUF-sized pieces so the card sees multi-
 * sector writes. Only one upload runs at a time (the page sends files one
 * after another); a second gets 503. */
#include "websync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "config.h"
#include "fwupdate.h"
#include "hal.h"
#include "vfs.h"

#define HDR_MAX   1536
#define WS_WBUF   (16 * 1024)
#define PATH_MAX_LEN 255

enum { S_FREE, S_HEADERS, S_BODY, S_RESPOND, S_DONE };

struct ws_conn {
    int         state;
    char        hdr[HDR_MAX + 1];
    int         hdr_len;
    uint32_t    body_left;
    vfs_file   *file;               /* upload being written, else NULL     */
    int         status;             /* error found before the body ended   */
    const char *msg;
    char        path[PATH_MAX_LEN + 1];
    char        out[256];
    int         out_len, out_pos;
    const char *body;
    int         body_len, body_pos;
    bool        firmware;           /* PUT /firmware: ripod.uf2           */
    char        reply[96];
};

static ws_conn   *conns;            /* WS_MAX_CONN, from ws_begin()  */
static uint8_t   *wbuf;              /* WS_WBUF bytes                  */
static int        wbuf_len;
static ws_conn   *uploader;         /* owner of wbuf */
static ws_stats_t stats;

static const char page[] =
    "<!DOCTYPE html>\n"
    "<html lang=\"en\"><head><meta charset=\"utf-8\">\n"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
    "<title>riPod Wi-Fi Sync</title>\n"
    "<style>\n"
    "body{font:16px/1.45 system-ui,sans-serif;max-width:40em;margin:2em auto;padding:0 1em;color:#111}\n"
    "h1{font-size:1.5em;margin-bottom:.3em}\nh2{font-size:1.15em;margin-top:2em}\n"
    ".b{display:inline-block;padding:.55em 1em;margin:.3em .4em .3em 0;border:1px solid #1c64d4;border-radius:6px;color:#1c64d4;cursor:pointer}\n"
    ".b:hover{background:#eef4fd}\n"
    "input{display:none}\n"
    "#drop{border:2px dashed #aab;border-radius:8px;padding:1.8em;text-align:center;color:#667;margin:1em 0}\n"
    "#drop.on{border-color:#1c64d4;background:#eef4fd}\n"
    "progress{width:100%;height:1.1em}\n"
    "#log{color:#a22;font-size:14px;white-space:pre-wrap}\n"
    "</style></head><body>\n"
    "<h1>riPod Wi-Fi Sync</h1>\n"
    "<p>Files are copied into the Music folder on the riPod's card, keeping their folders.\n"
    "MP3, FLAC, Ogg Vorbis and WAV songs appear in the library when you press MENU on the riPod to finish.</p>\n"
    "<label class=\"b\">Add folders<input id=\"d\" type=\"file\" webkitdirectory multiple></label>\n"
    "<label class=\"b\">Add files<input id=\"f\" type=\"file\" multiple></label>\n"
    "<div id=\"drop\">or drop files and folders here</div>\n"
    "<progress id=\"p\" value=\"0\" max=\"1\"></progress>\n"
    "<p id=\"s\">Nothing copied yet.</p>\n"
    "<div id=\"log\"></div>\n"
    "<h2>Firmware</h2>\n"
    "<p>To update the riPod, send it <code>ripod.uf2</code>. It checks the file, then asks before installing when you press MENU.</p>\n"
    "<label class=\"b\">Send ripod.uf2<input id=\"u\" type=\"file\" accept=\".uf2\"></label>\n"
    "<p id=\"us\"></p>\n"
    "<script>\n"
    "const $=i=>document.getElementById(i),q=[];let busy=0,tot=0,done=0,n=0,bad=0;\n"
    "function show(t){$('s').textContent=t;$('p').max=tot||1}\n"
    "function log(t){$('log').textContent+=t+'\\n'}\n"
    "function add(list){for(const[p,f]of list){if(p.split('/').some(s=>s[0]=='.'))continue;q.push([p,f]);tot+=f.size}if(!busy)next()}\n"
    "function next(){const it=q.shift();\n"
    " if(!it){busy=0;show(n+' file'+(n==1?'':'s')+' copied'+(bad?', '+bad+' failed':'')+'. Press MENU on the riPod when you are done.');return}\n"
    " busy=1;const[p,f]=it,x=new XMLHttpRequest();\n"
    " x.open('PUT','/upload/'+p.split('/').map(encodeURIComponent).join('/'));\n"
    " x.upload.onprogress=e=>{$('p').value=done+e.loaded};\n"
    " x.onload=()=>{if(x.status==201)n++;else{bad++;log(p+': '+x.responseText)}fin(f)};\n"
    " x.onerror=()=>{bad++;log(p+': connection lost');fin(f)};\n"
    " show('Copying '+p+' ('+(q.length+1)+' left)');x.send(f)}\n"
    "function fin(f){done+=f.size;$('p').value=done;next()}\n"
    "function walk(e,p,out){return new Promise(r=>{\n"
    " if(e.isFile)e.file(f=>{out.push([p+f.name,f]);r()},()=>r());\n"
    " else{const rd=e.createReader(),all=[];const more=()=>rd.readEntries(es=>{\n"
    "  if(!es.length)Promise.all(all).then(()=>r());else{es.forEach(x=>all.push(walk(x,p+e.name+'/',out)));more()}},()=>r());more()}})}\n"
    "$('u').onchange=e=>{const f=e.target.files[0];e.target.value='';if(!f)return;const x=new XMLHttpRequest(),u=$('us');\n"
    " x.open('PUT','/firmware');x.upload.onprogress=v=>{u.textContent='Sending '+Math.round(100*v.loaded/f.size)+'%'};\n"
    " u.textContent='Checking...';x.onload=()=>{u.textContent=x.status==201?x.responseText+' Press MENU on the riPod to install it.':'Not accepted: '+x.responseText};\n"
    " x.onerror=()=>{u.textContent='Connection lost'};x.send(f)};\n"
    "$('f').onchange=e=>{add([...e.target.files].map(f=>[f.name,f]));e.target.value=''};\n"
    "$('d').onchange=e=>{add([...e.target.files].map(f=>[f.webkitRelativePath||f.name,f]));e.target.value=''};\n"
    "const d=$('drop');\n"
    "d.ondragover=e=>{e.preventDefault();d.className='on'};\n"
    "d.ondragleave=()=>{d.className=''};\n"
    "d.ondrop=async e=>{e.preventDefault();d.className='';const out=[];\n"
    " await Promise.all([...e.dataTransfer.items].map(i=>i.webkitGetAsEntry()).filter(Boolean).map(x=>walk(x,'',out)));add(out)};\n"
    "</script></body></html>\n";

/* ---- responses ---- */

static const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    default:  return "Internal Server Error";
    }
}

static void respond(ws_conn *c, int status, const char *type, const char *body, int len)
{
    c->out_len = snprintf(c->out, sizeof c->out,
                          "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                          "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                          status, reason(status), type, len);
    c->out_pos = 0;
    c->body = body;
    c->body_len = len;
    c->body_pos = 0;
    c->state = S_RESPOND;
}

static void respond_text(ws_conn *c, int status, const char *msg)
{
    respond(c, status, "text/plain; charset=utf-8", msg, (int)strlen(msg));
}

/* ---- paths ---- */

static int hexval(int ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

/* A path segment is a plain, visible name: not empty, ".", ".." or hidden. */
static bool seg_ok(const char *s, int len) { return len > 0 && s[0] != '.'; }

/* "a%20b/c.ogg" (after "/upload/") -> WIFI_MUSIC_DIR "/a b/c.ogg". False if
 * the name is unsafe, has characters FAT doesn't allow, or is too long. */
static bool make_path(const char *src, char *out, int n)
{
    int o = snprintf(out, (size_t)n, "%s/", WIFI_MUSIC_DIR);
    int seg = o;
    for (const char *p = src; *p && *p != '?' && *p != '#'; p++) {
        int ch = (unsigned char)*p;
        if (ch == '%') {
            int h = hexval(p[1]), l = h < 0 ? -1 : hexval(p[2]);
            if (h < 0 || l < 0) return false;
            ch = h * 16 + l;
            p += 2;
        }
        if (ch < 0x20 || ch == 0x7f || strchr("\\:*?\"<>|", ch)) return false;
        if (ch == '/') {
            if (!seg_ok(out + seg, o - seg)) return false;
            seg = o + 1;
        }
        if (o >= n - 1) return false;
        out[o++] = (char)ch;
    }
    out[o] = 0;
    return seg_ok(out + seg, o - seg);
}

/* Creates each folder above the file. */
static void make_dirs(char *path)
{
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        vfs_mkdir(path);
        *p = '/';
    }
}

/* ---- uploads ---- */

static void upload_end(ws_conn *c, bool keep)
{
    if (c->file) {
        vfs_close(c->file);
        c->file = NULL;
        if (!keep) vfs_remove(c->path);
    }
    if (uploader == c) uploader = NULL;
    stats.receiving = false;
}

static bool flush(ws_conn *c)
{
    bool ok = wbuf_len == 0 || vfs_write(c->file, wbuf, wbuf_len) == wbuf_len;
    wbuf_len = 0;
    return ok;
}

static void store(ws_conn *c, const uint8_t *d, int n)
{
    while (n > 0 && c->file) {
        int k = WS_WBUF - wbuf_len < n ? WS_WBUF - wbuf_len : n;
        memcpy(wbuf + wbuf_len, d, (size_t)k);
        wbuf_len += k;
        d += k;
        n -= k;
        if (wbuf_len == WS_WBUF && !flush(c)) {
            upload_end(c, false);
            c->status = 500;
            c->msg = "Write failed. Is the card full?";
        }
    }
}

static void body_done(ws_conn *c)
{
    if (c->file) {
        bool ok = flush(c);
        upload_end(c, ok);
        if (!ok) { c->status = 500; c->msg = "Write failed. Is the card full?"; }
    }
    if (!c->status && c->firmware) {          /* check it before saying yes */
        fwu_info_t info;
        const char *why;
        vfs_remove(FWU_FILE);
        if (!fwu_check(FWU_TMP, &info, &why)) {
            vfs_remove(FWU_TMP);
            c->status = 400;
            c->msg = why;
        } else if (!vfs_rename(FWU_TMP, FWU_FILE)) {
            vfs_remove(FWU_TMP);
            c->status = 500;
            c->msg = "Can't save the file";
        } else {
            snprintf(stats.firmware, sizeof stats.firmware, "%s", info.version);
            snprintf(c->reply, sizeof c->reply, "riPod %s received.", info.version);
            respond_text(c, 201, c->reply);
            return;
        }
    }
    if (c->status) {
        stats.failed++;
        respond_text(c, c->status, c->msg);
    } else {
        stats.files++;
        respond_text(c, 201, "OK");
    }
}

/* ---- requests ---- */

static void headers_done(ws_conn *c)
{
    char *eol = strstr(c->hdr, "\r\n");
    *eol = 0;
    char *method = c->hdr, *target = strchr(method, ' '), *ver;
    if (!target || !(ver = strchr(target + 1, ' '))) { respond_text(c, 400, "Bad request"); return; }
    *target++ = 0;
    *ver = 0;

    long len = -1;
    bool chunked = false;
    for (char *l = eol + 2; *l; ) {
        char *e = strstr(l, "\r\n");
        if (!e) break;
        *e = 0;
        if (!strncasecmp(l, "Content-Length:", 15)) len = strtol(l + 15, NULL, 10);
        else if (!strncasecmp(l, "Transfer-Encoding:", 18)) chunked = true;
        l = e + 2;
    }

    if (!strcmp(method, "GET")) {
        if (!strcmp(target, "/") || !strcmp(target, "/index.html"))
            respond(c, 200, "text/html; charset=utf-8", page, (int)sizeof page - 1);
        else
            respond_text(c, 404, "Not found");
        return;
    }
    c->firmware = !strcmp(target, "/firmware");
    if (strcmp(method, "PUT") || (!c->firmware && strncmp(target, "/upload/", 8))) {
        respond_text(c, 405, "Not allowed");
        return;
    }
    if (len < 0 || chunked) { respond_text(c, 411, "Length required"); return; }

    /* Errors found now are answered after the body has been read (and
     * thrown away), so the browser sees the reply rather than a reset. */
    c->state = S_BODY;
    c->body_left = (uint32_t)len;
    if (c->firmware) {
        snprintf(c->path, sizeof c->path, "%s", FWU_TMP);
        vfs_mkdir(LIB_DIR);
        if (len == 0 || len % 512 || (uint32_t)len > FWU_MAX) {
            c->status = 400;
            c->msg = "Not a UF2 file";
        }
    } else if (!make_path(target + 8, c->path, sizeof c->path)) {
        c->status = 400;
        c->msg = "Bad file name";
    }
    if (c->status) {
        /* answered after the body */
    } else if (uploader) {
        c->status = 503;
        c->msg = "Busy with another file";
    } else {
        if (!c->firmware) make_dirs(c->path);
        c->file = vfs_open(c->path, VFS_WRITE);
        if (!c->file) {
            c->status = 500;
            c->msg = "Can't create the file";
        } else {
            uploader = c;
            wbuf_len = 0;
            stats.receiving = true;
            const char *base = c->firmware ? "ripod.uf2" : strrchr(c->path, '/') + 1;
            snprintf(stats.current, sizeof stats.current, "%s", base);
        }
    }
    if (!c->body_left) body_done(c);
}

/* ---- public ---- */

bool ws_begin(void)
{
    ws_end();
    conns = calloc(WS_MAX_CONN, sizeof *conns);
    wbuf = malloc(WS_WBUF);
    if (!conns || !wbuf) { ws_end(); return false; }
    memset(&stats, 0, sizeof stats);
    stats.last_activity_ms = hal_millis();
    return true;
}

void ws_end(void)
{
    if (conns)
        for (int i = 0; i < WS_MAX_CONN; i++)
            if (conns[i].state != S_FREE) ws_close(&conns[i]);
    free(conns);
    free(wbuf);
    conns = NULL;
    wbuf = NULL;
    uploader = NULL;
}

ws_conn *ws_open(void)
{
    if (!conns) return NULL;
    for (int i = 0; i < WS_MAX_CONN; i++) {
        ws_conn *c = &conns[i];
        if (c->state != S_FREE) continue;
        memset(c, 0, sizeof *c);
        c->state = S_HEADERS;
        stats.last_activity_ms = hal_millis();
        return c;
    }
    return NULL;
}

void ws_input(ws_conn *c, const void *data, int len)
{
    const uint8_t *d = data;
    stats.last_activity_ms = hal_millis();
    while (len > 0) {
        if (c->state == S_HEADERS) {
            if (c->hdr_len >= HDR_MAX) { respond_text(c, 431, "Request too large"); return; }
            c->hdr[c->hdr_len++] = (char)*d++;
            len--;
            if (c->hdr_len >= 4 && !memcmp(c->hdr + c->hdr_len - 4, "\r\n\r\n", 4)) {
                c->hdr[c->hdr_len] = 0;
                headers_done(c);
            }
        } else if (c->state == S_BODY) {
            int n = (uint32_t)len < c->body_left ? len : (int)c->body_left;
            store(c, d, n);
            d += n;
            len -= n;
            c->body_left -= (uint32_t)n;
            if (!c->body_left) body_done(c);
        } else {
            return;                     /* after the request: ignored */
        }
    }
}

int ws_output(ws_conn *c, const uint8_t **data)
{
    if (c->state != S_RESPOND) return 0;
    if (c->out_pos < c->out_len) {
        *data = (const uint8_t *)c->out + c->out_pos;
        return c->out_len - c->out_pos;
    }
    if (c->body_pos < c->body_len) {
        *data = (const uint8_t *)c->body + c->body_pos;
        return c->body_len - c->body_pos;
    }
    c->state = S_DONE;
    return 0;
}

void ws_sent(ws_conn *c, int n)
{
    if (c->out_pos < c->out_len) c->out_pos += n;
    else c->body_pos += n;
}

bool ws_finished(ws_conn *c)
{
    const uint8_t *d;
    return c->state == S_DONE || (c->state == S_RESPOND && !ws_output(c, &d));
}

void ws_close(ws_conn *c)
{
    if (c->file) stats.failed++;        /* connection lost mid-upload */
    upload_end(c, false);
    c->state = S_FREE;
}

void ws_get_stats(ws_stats_t *s) { *s = stats; }
