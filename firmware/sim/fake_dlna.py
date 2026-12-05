#!/usr/bin/env python3
"""A small DLNA/UPnP media server for the simulator's tests (run_tests.sh).

Serves the folders under <root> as a ContentDirectory, and answers SSDP
searches sent straight to it (the simulator sends its M-SEARCH to
SIM_SSDP instead of the multicast group). It exercises what real servers
do differently:

  * the control URL is relative to the description's URL (no URLBase);
  * Browse replies are chunked, and at most PAGE items long, so the client
    has to page;
  * the root folder's Result is XML-escaped, other folders' are CDATA;
  * non-audio items (images) are listed too, for the client to skip;
  * FLAC is linked through a redirect;
  * files honour Range requests (for seeking).

Each request is logged to stdout, one line each, for the test to check.

Usage: fake_dlna.py <root> <http_port> <ssdp_port>
"""
import html
import os
import re
import socket
import sys
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT, HTTP_PORT, SSDP_PORT = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
HOST = "127.0.0.1"
PAGE = 7
MIME = {".mp3": "audio/mpeg", ".flac": "audio/flac", ".ogg": "audio/ogg",
        ".wav": "audio/wav", ".jpg": "image/jpeg"}
DURATION = "0:00:03.000"

DESC = f"""<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0">
  <specVersion><major>1</major><minor>0</minor></specVersion>
  <device>
    <deviceType>urn:schemas-upnp-org:device:MediaServer:1</deviceType>
    <friendlyName>Test Media &amp; Server</friendlyName>
    <UDN>uuid:4d696e69-444c-164e-9d41-000000000001</UDN>
    <serviceList>
      <service>
        <serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType>
        <serviceId>urn:upnp-org:serviceId:ConnectionManager</serviceId>
        <controlURL>cm/control</controlURL>
      </service>
      <service>
        <serviceType>urn:schemas-upnp-org:service:ContentDirectory:1</serviceType>
        <serviceId>urn:upnp-org:serviceId:ContentDirectory</serviceId>
        <controlURL>cd/control</controlURL>
      </service>
    </serviceList>
  </device>
</root>
"""


def log(msg):
    print(msg, flush=True)


def children(obj_id):
    """(is_folder, object id or relative path, title) for a folder's entries."""
    rel = "" if obj_id == "0" else obj_id
    path = os.path.join(ROOT, rel)
    out = []
    for name in sorted(os.listdir(path)):
        full = os.path.join(path, name)
        r = os.path.join(rel, name) if rel else name
        if os.path.isdir(full):
            out.append((True, r, name))
        elif os.path.splitext(name)[1].lower() in MIME:
            out.append((False, r, os.path.splitext(name)[0]))
    return out


def didl(entries, obj_id):
    e = html.escape
    parts = ['<DIDL-Lite xmlns="urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/" '
             'xmlns:dc="http://purl.org/dc/elements/1.1/" '
             'xmlns:upnp="urn:schemas-upnp-org:metadata-1-0/upnp/">']
    for folder, r, title in entries:
        if folder:
            parts.append(f'<container id="{e(r)}" parentID="{e(obj_id)}" restricted="1">'
                         f'<dc:title>{e(title)}</dc:title>'
                         '<upnp:class>object.container.storageFolder</upnp:class></container>')
            continue
        ext = os.path.splitext(r)[1].lower()
        q = urllib.parse.quote(r)
        url = f"http://{HOST}:{HTTP_PORT}/{'redirect' if ext == '.flac' else 'media'}/{q}"
        cls = "object.item.imageItem.photo" if ext == ".jpg" else "object.item.audioItem.musicTrack"
        parts.append(f'<item id="{e(r)}" parentID="{e(obj_id)}" restricted="1">'
                     f'<dc:title>{e(title)}</dc:title><upnp:class>{cls}</upnp:class>'
                     '<upnp:artist>DLNA Artist</upnp:artist><upnp:album>DLNA Album</upnp:album>'
                     f'<res protocolInfo="http-get:*:{MIME[ext]}:*" duration="{DURATION}">'
                     f'{e(url)}</res></item>')
    parts.append("</DIDL-Lite>")
    return "".join(parts)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send_body(self, code, body, ctype, chunked=False):
        data = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
        else:
            self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        if not chunked:
            self.wfile.write(data)
            return
        for i in range(0, len(data), 300):            # small, uneven chunks
            piece = data[i:i + 300]
            self.wfile.write(b"%x\r\n" % len(piece) + piece + b"\r\n")
        self.wfile.write(b"0\r\n\r\n")

    def do_GET(self):
        path = urllib.parse.unquote(self.path)
        if path == "/desc.xml":
            log("GET description")
            return self.send_body(200, DESC, 'text/xml; charset="utf-8"')
        if path.startswith("/redirect/"):
            log(f"GET redirect {path[10:]}")
            self.send_response(302)
            self.send_header("Location", "/media/" + urllib.parse.quote(path[10:]))
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            return
        if path.startswith("/media/"):
            full = os.path.join(ROOT, path[7:])
            if ".." in path or not os.path.isfile(full):
                return self.send_body(404, "not found", "text/plain")
            data = open(full, "rb").read()
            m = re.match(r"bytes=(\d+)-", self.headers.get("Range", ""))
            start = int(m.group(1)) if m else 0
            log(f"GET media {path[7:]} from {start}")
            self.send_response(206 if m else 200)
            self.send_header("Content-Type", MIME.get(os.path.splitext(full)[1].lower(), "application/octet-stream"))
            self.send_header("Content-Length", str(len(data) - start))
            if m:
                self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
            self.send_header("Connection", "close")
            self.end_headers()
            try:
                self.wfile.write(data[start:])
            except (BrokenPipeError, ConnectionResetError):
                pass                                  # the player moved on
            return
        self.send_body(404, "not found", "text/plain")

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        action = self.headers.get("SOAPACTION", "")
        if self.path != "/cd/control" or "#Browse" not in action:
            return self.send_body(500, "unsupported", "text/plain")
        get = lambda tag: html.unescape(re.search(f"<{tag}>(.*?)</{tag}>", body, re.S).group(1))
        obj, start, count = get("ObjectID"), int(get("StartingIndex")), int(get("RequestedCount"))
        all_entries = children(obj)
        page = all_entries[start:start + min(count or PAGE, PAGE)]
        log(f"Browse {obj!r} from {start}: {len(page)} of {len(all_entries)}")
        doc = didl(page, obj)
        result = html.escape(doc) if obj == "0" else f"<![CDATA[{doc}]]>"
        reply = ('<?xml version="1.0" encoding="utf-8"?>'
                 '<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
                 's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>'
                 '<u:BrowseResponse xmlns:u="urn:schemas-upnp-org:service:ContentDirectory:1">'
                 f'<Result>{result}</Result><NumberReturned>{len(page)}</NumberReturned>'
                 f'<TotalMatches>{len(all_entries)}</TotalMatches><UpdateID>1</UpdateID>'
                 '</u:BrowseResponse></s:Body></s:Envelope>')
        self.send_body(200, reply, 'text/xml; charset="utf-8"', chunked=True)


def ssdp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((HOST, SSDP_PORT))
    while True:
        msg, addr = s.recvfrom(2048)
        if not msg.startswith(b"M-SEARCH"):
            continue
        log("SSDP search")
        reply = ("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nEXT:\r\n"
                 f"LOCATION: http://{HOST}:{HTTP_PORT}/desc.xml\r\n"
                 "SERVER: Linux/6 UPnP/1.0 fake_dlna/1.0\r\n"
                 "ST: urn:schemas-upnp-org:service:ContentDirectory:1\r\n"
                 "USN: uuid:4d696e69-444c-164e-9d41-000000000001::"
                 "urn:schemas-upnp-org:service:ContentDirectory:1\r\n\r\n")
        for _ in range(2):                            # servers often repeat
            s.sendto(reply.encode(), addr)


threading.Thread(target=ssdp, daemon=True).start()
log(f"fake_dlna: http {HTTP_PORT}, ssdp {SSDP_PORT}")
ThreadingHTTPServer((HOST, HTTP_PORT), Handler).serve_forever()
