"""A local Stremio addon with one title and one stream of every kind. usage: addon.py PORT MEDIA_DIR"""
import http.server, io, json, os, sys, urllib.parse, zipfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import media_rig as R
PORT, ROOT = int(sys.argv[1]), sys.argv[2]; B = f"http://127.0.0.1:{PORT}"
V = [{"id": f"mq:show:1:{e}", "season": 1, "episode": e, "title": f"Pattern {e}", "released": "2026-01-0%dT00:00:00.000Z" % e} for e in (1, 2)]
M = {"id": "mq:show", "type": "series", "name": "Test Patterns", "description": "Generated clips for checking playback.", "videos": V}
S = [{"name": "Direct\nH.264", "title": "clip.mkv, needs a Referer header", "url": B + "/media/clip.mkv", "behaviorHints": {"bingeGroup": "g1", "proxyHeaders": {"request": {"Referer": "https://foyerlight.test/"}}}},
     {"name": "Torrent\nSintel", "title": "Sintel (2010), Blender Foundation, CC BY 3.0", "infoHash": "08ada5a7a6183aae1e09d831df6748d566095a10", "sources": ["tracker:udp://explodie.org:6969", "tracker:udp://tracker.opentrackr.org:1337", "dht:08ada5a7a6183aae1e09d831df6748d566095a10"]},
     {"name": "YouTube", "ytId": "eRsGyueVLvQ"}, {"name": "Web page", "externalUrl": "https://example.com"}, {"name": "Usenet", "nzbUrl": B + "/x.nzb"}, {"name": "Broken link", "url": B + "/media/none.mp4"}]
CLIP = open(os.path.join(ROOT, "clip.mkv"), "rb").read(); ARC = {}; STORE = {}
def arc(fs): ARC.update(fs); return [{"url": f"{B}/arc/{n}"} for n, _ in fs]
def zipped(m): b = io.BytesIO(); z = zipfile.ZipFile(b, "w", m, compresslevel=1); z.writestr("readme.txt", "hi"); z.writestr("clip.mkv", CLIP); z.close(); return b.getvalue()
V5 = R.rar5([("clip.mkv", CLIP)], 5000000, "clip"); ARC["x.nzb"] = R.post(V5, STORE).encode(); ARC["gone.nzb"] = ARC["x.nzb"].replace(b"@test", b"@lost"); R.news(STORE, port=PORT + 5)
NS = f"nntp://me%40x:p%3Aw%2F1@127.0.0.1:{PORT + 5}/4"
S = [x for x in S if x["name"] != "Usenet"]; S[1:1] = [{"name": "RAR", "rarUrls": arc(V5)}, {"name": "ZIP stored", "zipUrls": arc([("s.zip", zipped(0))])}, {"name": "ZIP compressed", "zipUrls": arc([("d.zip", zipped(8))])},
    {"name": "Usenet", "nzbUrl": B + "/arc/x.nzb", "servers": [NS]}, {"name": "Usenet\nown server", "nzbUrl": B + "/arc/x.nzb"}, {"name": "Usenet\nexpired", "nzbUrl": B + "/arc/gone.nzb", "servers": [NS]}]
S[:0] = [{"name": "Embedded\nsubtitles", "url": B + "/media/subbed.mkv", "behaviorHints": {"proxyHeaders": {"request": {"Referer": "https://foyerlight.test/"}}}},
    {"name": "HTTPS file", "url": "https://media.w3.org/2010/05/sintel/trailer.mp4"}, {"name": "HTTPS HLS", "url": "https://test-streams.mux.dev/x36xhzz/x36xhzz.m3u8"}]
S.append({"name": "Direct\nno ranges", "url": f"http://127.0.0.1:{R.web(ROOT, PORT + 6)}/norange/clip.mkv"}) # the app has to leave this one to FFmpeg
for x in S:
    if x["name"].startswith("Direct\nH.264"): x.setdefault("behaviorHints", {})["bingeGroup"] = "test" # so the next episode gets prepared
# The first match is broken on purpose: the app has to go on to the next one. The Spanish one comes over https.
SUBS = [{"id": "0", "lang": "eng", "url": B + "/media/none.srt"}, {"id": "1", "lang": "eng", "url": B + "/media/subs.srt"}, {"id": "2", "lang": "spa", "url": os.environ.get("HTTPS_SUB", B + "/media/subs.srt")}]
class H(http.server.SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, f, *a): print(f % a, "| referer:", self.headers.get("Referer"), "| range:", self.headers.get("Range"), flush=True)
    def do_GET(self):
        p = urllib.parse.unquote(self.path)
        if p.startswith("/arc/"): return self.media(p[5:], ARC.get(p[5:]))
        if p.startswith("/media/"): return self.media(os.path.join(ROOT, os.path.basename(p)))
        r = {"/manifest.json": {"id": "test.foyerlight", "version": "1.0.0", "name": "Foyerlight test", "description": "Every stream type", "resources": ["catalog", "meta", "stream", "subtitles"], "types": ["series"], "idPrefixes": ["mq:"], "catalogs": [{"type": "series", "id": "t", "name": "Test titles"}]},
             "/catalog/series/t.json": {"metas": [{k: M[k] for k in ("id", "type", "name", "description")}]}, "/meta/series/mq:show.json": {"meta": M}}.get(p)
        if p.startswith("/stream/"): r = {"streams": S}
        if p.startswith("/subtitles/"): r = {"subtitles": SUBS}
        self.out(200 if r else 404, "application/json", json.dumps(r or {}).encode())
    def out(self, c, t, b, h={}):
        self.send_response(c); self.send_header("Content-Type", t); self.send_header("Content-Length", str(len(b))); [self.send_header(k, v) for k, v in h.items()]; self.end_headers(); self.wfile.write(b)
    def media(self, f, d=None):
        if d is None and (not os.path.exists(f) or (f.endswith(".mkv") and not self.headers.get("Referer"))): return self.out(403, "text/plain", b"no")
        d = d or open(f, "rb").read(); r = self.headers.get("Range"); a = int(r[6:].split("-")[0]) if r else 0; e = r[6:].split("-")[1] if r else ""; e = int(e) + 1 if e else len(d)
        self.out(206 if r else 200, "video/x-matroska", d[a:e], {"Accept-Ranges": "bytes", "Content-Range": f"bytes {a}-{e-1}/{len(d)}"})
http.server.ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()
