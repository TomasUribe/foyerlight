"""Test material for archive and Usenet streams: a RAR 4/5 writer (stored files only), a web server with ranges, and a news server."""
import http.server, os, random, socket, ssl, struct, subprocess, threading, time, zlib
def vint(n):
    o = b""
    while True:
        o += bytes([n & 127 | (128 if n > 127 else 0)]); n >>= 7
        if not n: return o
def rar4(files, vol, base, old=False):
    """files: [(name, bytes)]. Returns [(volume name, bytes)]."""
    def head(t, fl, body): h = struct.pack("<BHH", t, fl, 7 + len(body)) + body; return struct.pack("<H", zlib.crc32(h) & 0xffff) + h
    out, cur = [], b""
    def begin(): return b"Rar!\x1a\x07\x00" + head(0x73, (0x11 if not old else 1) | (0x100 if not out else 0) if vol else 0, b"\0" * 6)
    cur = begin()
    for name, d in files:
        p = 0; first = True; n = name.encode()
        while first or p < len(d):
            room = (vol - len(cur) - 32 - len(n) - 7) if vol else len(d)
            if room <= 0: out.append(cur + head(0x7b, 0x4001, b"")); cur = begin(); continue
            c = d[p:p + room]; after = p + len(c) < len(d)
            crc = zlib.crc32(c) if after else zlib.crc32(d)
            cur += head(0x74, 0x8000 | (0 if first else 1) | (2 if after else 0), struct.pack("<IIBIIBBHI", len(c), len(d), 3, crc, 0x5a21a000, 20, 0x30, len(n), 0x81a4) + n) + c
            p += len(c); first = False
            if after: out.append(cur + head(0x7b, 0x4001, b"")); cur = begin()
    out.append(cur + head(0x7b, 0x4000, b""))
    w = max(2, len(str(len(out))))
    if len(out) == 1: return [(base + ".rar", out[0])]
    return [((base + (".rar" if i == 0 else f".r{i-1:02d}")) if old else f"{base}.part{i+1:0{w}d}.rar", b) for i, b in enumerate(out)]
def rar5(files, vol, base, method=0, locked=False):
    def head(t, fl, body, data=None):
        b = vint(t) + vint(fl) + (vint(data) if data is not None else b"") + body; b = vint(len(b)) + b; return struct.pack("<I", zlib.crc32(b)) + b
    out = []
    def begin(): i = len(out); return b"Rar!\x1a\x07\x01\x00" + head(1, 0, (vint(3) + vint(i) if i else vint(1)) if vol else vint(0))
    cur = begin(); end = lambda more: head(5, 0, vint(1 if more else 0))
    for name, d in files:
        p = 0; first = True; n = name.encode()
        while first or p < len(d):
            room = (vol - len(cur) - 60 - len(n)) if vol else len(d)
            if room <= 0: out.append(cur + end(True)); cur = begin(); continue
            c = d[p:p + room]; after = p + len(c) < len(d); crc = zlib.crc32(c) if after else zlib.crc32(d)
            cur += head(2, 2 | (0 if first else 8) | (16 if after else 0), vint(4) + vint(len(d)) + vint(0o100644) + struct.pack("<I", crc) + vint(method << 7) + vint(1) + vint(len(n)) + n, len(c)) + c
            p += len(c); first = False
            if after: out.append(cur + end(True)); cur = begin()
    out.append(cur + end(False)); w = max(2, len(str(len(out))))
    return [(base + ".rar", out[0])] if len(out) == 1 else [(f"{base}.part{i+1:0{w}d}.rar", b) for i, b in enumerate(out)]
class Pace: # connections open, requests served, and the line shared by /slow/
    lock = threading.Lock(); busy = 0; peak = 0; hops = 0; conns = 0; reqs = 0
class Web(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"; root = "."
    def log_message(self, *a): pass
    def setup(self): super().setup(); self.fresh = True
    def do_GET(self):
        path = self.path.split("?")[0]; mode = path.split("/")[1] if path.count("/") > 1 else ""
        if mode in ("slow", "hop2"): # every connection is 100 ms away, costs two round trips to open, and carries 2.5 MB/s
            time.sleep(.3 if self.fresh else .1)
            with Pace.lock: Pace.conns += self.fresh; Pace.reqs += 1; Pace.hops += mode == "hop2"
            self.fresh = False
        if mode == "hop2": self.send_response(302); self.send_header("Location", "/slow" + path[5:]); self.send_header("Content-Length", "0"); self.end_headers(); return
        if mode == "two": # refuses a third request at the same time
            with Pace.lock: Pace.busy += 1; over = Pace.busy > 2
            try:
                if over: self.send_response(503); self.send_header("Content-Length", "0"); self.end_headers(); return
                time.sleep(.02); return self.file(path, mode)
            finally:
                with Pace.lock: Pace.busy -= 1
        self.file(path, mode)
    def file(self, path, mode):
        plain = path.startswith("/norange/"); path = path.replace("/norange/", "/")
        if path.startswith("/hop/"): self.send_response(302); self.send_header("Location", path[4:]); self.send_header("Content-Length", "0"); self.end_headers(); return
        try: d = open(os.path.join(self.root, os.path.basename(path)), "rb").read()
        except OSError: self.send_response(404); self.send_header("Content-Length", "0"); self.end_headers(); return
        r = self.headers.get("Range"); st, a, e = 200, 0, len(d)
        if r and not plain:
            x, y = r.split("=")[1].split("-"); a = int(x); e = min(len(d), int(y) + 1 if y else len(d)); st = 206
            if a >= len(d): self.send_response(416); self.send_header("Content-Range", f"bytes */{len(d)}"); self.send_header("Content-Length", "0"); self.end_headers(); return
        self.send_response(st); self.send_header("Content-Length", str(e - a))
        if st == 206: self.send_header("Content-Range", f"bytes {a}-{e-1}/{len(d)}")
        self.end_headers()
        try:
            if mode == "slow":
                for i in range(a, e, 65536): self.wfile.write(d[i:min(e, i + 65536)]); time.sleep(65536 / 2.5e6)
            elif mode == "cuts" and e - a > 200000 and random.random() < .4: self.wfile.write(d[a:a + 150000]); self.wfile.flush(); self.close_connection = True
            else: self.wfile.write(d[a:e])
        except OSError: pass
def web(root, port=0):
    h = type("W", (Web,), {"root": root}); s = http.server.ThreadingHTTPServer(("127.0.0.1", port), h); s.daemon_threads = True; threading.Thread(target=s.serve_forever, daemon=True).start(); return s.server_address[1]
ROT = bytes((i + 42) & 255 for i in range(256))
def yenc(name, data, part, total, off, size):
    c = data.translate(ROT); ls = []
    for i in range(0, len(c), 128):
        l = c[i:i + 128].replace(b"=", b"=}").replace(b"\0", b"=@").replace(b"\n", b"=J").replace(b"\r", b"=M"); ls.append(b"." + l if l[:1] == b"." else l)
    return b"\r\n".join([f"=ybegin part={part} total={total} line=128 size={size} name={name}".encode(), f"=ypart begin={off+1} end={off+len(data)}".encode(), *ls, f"=yend size={len(data)} part={part} pcrc32={zlib.crc32(data):08x}".encode()]) + b"\r\n"
def post(files, store, seg=700000, names=None):
    """Adds the articles to store and returns the NZB text. names: subject names, when they should differ from the real ones."""
    x = ['<?xml version="1.0" encoding="UTF-8"?>\n<nzb xmlns="http://www.newzbin.com/DTD/2003/nzb">']
    for k, (n, d) in enumerate(files):
        shown = names[k] if names else n; t = (len(d) + seg - 1) // seg
        x.append(f'<file poster="a@b" date="1" subject="[{k+1}/{len(files)}] - &quot;{shown}&quot; yEnc (1/{t})"><groups><group>alt.test</group></groups><segments>')
        for i in range(t):
            mid = f"{random.getrandbits(80):x}.{k}.{i}@test"; a = yenc(shown, d[i*seg:(i+1)*seg], i + 1, t, i * seg, len(d)); store[mid] = a; x.append(f'<segment bytes="{len(a)}" number="{i+1}">{mid}</segment>')
        x.append("</segments></file>")
    return "\n".join(x) + "</nzb>"
def news(store, user="me@x", pw="p:w/1", gone=(), limit=99, tls=None, port=0, hang=0):
    """gone: article ids this server doesn't have. hang: drop the connection after this many articles."""
    s = socket.create_server(("127.0.0.1", port)); live = [0]; lock = threading.Lock(); ctx = None
    if tls: ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(*tls)
    def serve(c):
        with lock: live[0] += 1; over = live[0] > limit
        try:
            if ctx: c = ctx.wrap_socket(c, server_side=True)
            f = c.makefile("rb")
            if over: c.sendall(b"502 too many connections\r\n"); return
            c.sendall(b"200 hello\r\n"); ok = not user; who = ""; sent = 0
            for l in f:
                l = l.decode("latin1").rstrip("\r\n"); u = l.upper()
                if u.startswith("AUTHINFO USER "): who = l[14:]; c.sendall(b"381 password\r\n")
                elif u.startswith("AUTHINFO PASS "): ok = who == user and l[14:] == pw; c.sendall(b"281 ok\r\n" if ok else b"481 wrong login\r\n")
                elif not ok: c.sendall(b"480 login first\r\n")
                elif u.startswith("BODY <"):
                    m = l[6:-1]
                    if m in store and m not in gone:
                        sent += 1
                        if hang and sent > hang: c.sendall(b"222 0\r\n" + store[m][:5000]); return
                        c.sendall(b"222 0 <" + m.encode() + b">\r\n" + store[m] + b".\r\n")
                    else: c.sendall(b"430 no such article\r\n")
                elif u == "QUIT": c.sendall(b"205 bye\r\n"); return
                else: c.sendall(b"500 what\r\n")
        except OSError: pass
        finally:
            with lock: live[0] -= 1
            try: c.shutdown(socket.SHUT_RDWR)
            except OSError: pass
            c.close()
    def loop():
        while True: threading.Thread(target=serve, args=(s.accept()[0],), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start(); return s.getsockname()[1]
def cert(d):
    k, c = os.path.join(d, "k.pem"), os.path.join(d, "c.pem"); subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "30", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"], check=True, capture_output=True); return c, k
