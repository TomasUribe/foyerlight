"""The catalog in the screenshots: Blender's open movies, with artwork made here. usage: demo.py PORT SINTEL_MP4 FRAMES_DIR"""
import http.server, io, json, os, sys, urllib.parse
from PIL import Image, ImageDraw, ImageFont
PORT, FILM, FR = int(sys.argv[1]), sys.argv[2], sys.argv[3]; B = f"http://127.0.0.1:{PORT}"; F = "/usr/share/fonts/truetype/lato/Lato-Black.ttf"
M = [("sintel", "Sintel", "2010", "15 min", "A lonely young woman searches the world for the baby dragon she once cared for.", ["Fantasy", "Adventure"], 0),
     ("bbb", "Big Buck Bunny", "2008", "10 min", "A gentle giant rabbit takes revenge on three bullies.", ["Comedy"], (96, 150, 72)), ("tos", "Tears of Steel", "2012", "12 min", "A group of scientists tries to save the world from robots in Amsterdam.", ["Science fiction"], (70, 110, 150)),
     ("ed", "Elephants Dream", "2006", "11 min", "Two men explore an endless, strange machine.", ["Science fiction"], (150, 80, 60)), ("cl", "Cosmos Laundromat", "2015", "12 min", "A sheep on a desolate island meets a salesman.", ["Drama"], (120, 90, 160)),
     ("spring", "Spring", "2019", "8 min", "A shepherd girl and her dog face ancient spirits.", ["Fantasy"], (70, 140, 120)), ("coffee", "Coffee Run", "2020", "3 min", "Fuelled by caffeine, a woman runs through her memories.", ["Comedy"], (180, 120, 60)), ("sprite", "Sprite Fright", "2021", "10 min", "Teenagers meet mushroom creatures in an English forest.", ["Comedy", "Horror"], (150, 60, 90)), ("charge", "Charge", "2022", "4 min", "An old man breaks into a battery factory.", ["Action"], (190, 90, 40))]
def png(i): b = io.BytesIO(); i.save(b, "PNG"); return b.getvalue()
def poster(m):
    im = Image.new("RGB", (480, 711)); d = ImageDraw.Draw(im)
    if not m[6]:
        f = Image.open(os.path.join(FR, "270.png")).convert("RGB"); h = f.height; w = int(h * 480 / 711); x = int(f.width * .513 - w / 2); im.paste(f.crop((x, 0, x + w, h)).resize((480, 711)))
        g = Image.new("L", (1, 711)); [g.putpixel((0, y), max(0, int((y - 430) / 281 * 235))) for y in range(711)]; im.paste((11, 16, 21), (0, 0), g.resize((480, 711)))
    else:
        for y in range(711): k = 1 - y / 711 * .75; d.line((0, y, 480, y), fill=tuple(int(c * k) for c in m[6]))
        n = sum(map(ord, m[1])); [d.ellipse((240 - r + n % 90 - 45, 240 - r, 240 + r + n % 90 - 45, 240 + r), outline=tuple(min(255, c + 45) for c in m[6]), width=3) for r in range(40, 330, 24 + n % 14)]
    f = ImageFont.truetype(F, 62); y = 690; ls = m[1].split(); [d.text((34, y - 66 * (len(ls) - i)), l, font=f, fill=(238, 242, 245)) for i, l in enumerate(ls)]; return png(im)
IMG = {f"/p/{m[0]}.png": poster(m) for m in M}; IMG["/bg.png"] = png(Image.open(os.path.join(FR, "550.png")).convert("RGB").crop((60, 0, 835, 436)).resize((1920, 1080)))
def meta(m): return {"id": "demo:" + m[0], "type": "movie", "name": m[1], "releaseInfo": m[2], "runtime": m[3], "description": m[4], "genres": m[5], "poster": f"{B}/p/{m[0]}.png", **({"background": B + "/bg.png", "director": ["Colin Levy"], "cast": ["Halina Reijn", "Thom Hoffman"]} if m[0] == "sintel" else {})}
S = [{"name": "Open films\n1080p", "title": "Sintel (2010)\nDirect link", "url": B + "/film.mp4"}, {"name": "Open films\n720p", "title": "Sintel (2010)\n129 MB   24 seeders", "infoHash": "08ada5a7a6183aae1e09d831df6748d566095a10"}, {"name": "Open films\n1080p", "title": "Sintel.2010.part01.rar\n12 parts, read as you watch", "rarUrls": [{"url": B + "/a.rar"}]}, {"name": "Open films\n1080p", "title": "Sintel (2010)\nUsenet, 1.1 GB", "nzbUrl": B + "/a.nzb"}, {"name": "Open films\n480p", "title": "Sintel.2010.zip\n84 MB", "zipUrls": [{"url": B + "/a.zip"}]}]
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        p = urllib.parse.unquote(self.path); r = None
        if p == "/film.mp4":
            n = os.path.getsize(FILM); a, _, e = (self.headers.get("Range") or "bytes=0-")[6:].partition("-"); a = int(a); e = int(e) + 1 if e else n; self.send_response(206); self.send_header("Content-Type", "video/mp4"); self.send_header("Content-Length", str(e - a)); self.send_header("Content-Range", f"bytes {a}-{e-1}/{n}"); self.end_headers()
            with open(FILM, "rb") as f:
                f.seek(a)
                try:
                    while a < e: b = f.read(min(65536, e - a)); self.wfile.write(b); a += len(b)
                except OSError: pass
            return
        if p in IMG: return self.out("image/png", IMG[p])
        if p == "/manifest.json": r = {"id": "demo.open", "version": "1.0.0", "name": "Open films", "description": "Films anyone may share", "resources": ["catalog", "meta", "stream"], "types": ["movie"], "idPrefixes": ["demo:"], "catalogs": [{"type": "movie", "id": "a", "name": "Blender open movies"}, {"type": "movie", "id": "b", "name": "Short films"}]}
        if p == "/catalog/movie/a.json": r = {"metas": [meta(m) for m in M]}
        if p == "/catalog/movie/b.json": r = {"metas": [meta(m) for m in M[:0:-1]]}
        if p.startswith("/meta/movie/"): r = {"meta": next(meta(m) for m in M if p.endswith(m[0] + ".json"))}
        if p.startswith("/stream/"): r = {"streams": S}
        self.out("application/json", json.dumps(r or {}).encode(), 200 if r else 404)
    def out(self, t, b, c=200): self.send_response(c); self.send_header("Content-Type", t); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
http.server.ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()
