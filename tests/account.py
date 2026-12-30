"""A stand-in Stremio account server for tests: account.py PORT [--flaky]. --flaky: the first two addon list requests fail.
Approves the device link on the second poll and holds 45 addons, some deliberately awkward. GET /state shows what a client changed."""
import http.server, json, sys, threading, time
port, flaky = int(sys.argv[1]), "--flaky" in sys.argv; B = f"http://127.0.0.1:{port}/addon/"
def man(i, name, **k): return {"id": i, "name": name, "version": "1.0.0", "types": ["movie", "series"], "resources": ["stream"], "catalogs": [], **k}
def d(url, m, **f): return {"transportUrl": url, "transportName": "", "manifest": m, "flags": f}
A = [d(B + "cinemeta/manifest.json", man("com.linvo.cinemeta", "Cinemeta", resources=["catalog", "meta"], catalogs=[{"type": "movie", "id": "top", "name": "Popular"}]), official=True, protected=True)]
A += [d(B + f"n{i}/manifest.json", man(f"org.test.n{i}", f"Addon {i}")) for i in range(36)]
A += [d(B + "eyJrZXkiOiJzZWNyZXQifQ%3D%3D%7Cq=1080p/manifest.json", man("org.torrents", "Torrents 1080p")), d(B + "sort=size%7Cq=4k/manifest.json", man("org.torrents", "Torrents 4K")),  # same id, two setups
      d(B + "query/manifest.json?token=abc&x=1", man("org.query", "Token in the address")), d(B + "utf/manifest.json", man("org.utf", "Películas ñ 日本語 \"quoted\" \\ 😀")),
      d(B + "fat/manifest.json", man("org.fat", "Huge manifest", catalogs=[{"type": "movie", "id": f"c{i}", "name": "x" * 900, "extra": [{"name": "search", "isRequired": True}]} for i in range(3000)])),
      d(B + "nomanifest/manifest.json", None), d("http://127.0.0.1:11470/local-addon/manifest.json", man("org.stremio.local", "Local Files"), official=True, protected=True), d("https://old.example/stremio/v1", man("org.old", "Pre-2018 addon"))]
A += [d(u, None) for u in sys.argv[2:] if u.startswith("http")]  # extra addons, for example tests/addon.py
S = {"addons": A, "sets": 0, "polls": 0, "gets": 0, "library": [{"_id": "tt1727587", "type": "movie", "name": "Sintel", "poster": None, "removed": False, "temp": False, "_mtime": "2026-12-01T00:00:00.000Z", "state": {"timeOffset": 60000, "duration": 888000, "video_id": "tt1727587"}}]}
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def say(self, v, code=200): b = json.dumps(v).encode(); self.send_response(code); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        p = self.path
        if p.startswith("/create"): self.say({"result": {"success": True, "code": "TEST", "link": f"http://127.0.0.1:{port}/link", "qrcode": ""}})
        elif p.startswith("/read"): S["polls"] += 1; self.say({"result": {"success": True, "authKey": "test-key"}} if S["polls"] > 1 else {"error": {"message": "Not yet", "code": 101}})
        elif p == "/state": self.say({"names": [(x["manifest"] or {}).get("name") for x in S["addons"]], "urls": [x["transportUrl"] for x in S["addons"]], "sets": S["sets"], "gets": S["gets"]})
        elif p.startswith("/addon/nomanifest/manifest"): self.say(man("org.fetched", "Fetched from the addon"))
        elif p.startswith("/addon/new"): self.say(man(p.split("/")[2], p.split("/")[2]))
        else: self.say({"metas": [], "streams": []})
    def do_POST(self):
        b = json.loads(self.rfile.read(int(self.headers["Content-Length"]))); m = self.path.strip("/")
        if b.get("authKey") != "test-key": return self.say({"error": {"message": "Session does not exist", "code": 1}})
        if m == "getUser": return self.say({"result": {"email": "test@example.com"}})
        if m == "addonCollectionGet":
            S["gets"] += 1
            if flaky and S["gets"] == 1: return self.say({"oops": 1}, 503)
            if flaky and S["gets"] == 2: self.close_connection = True; return  # hang up without an answer
            v = json.loads(json.dumps(S["addons"])); time.sleep(1); return self.say({"result": {"addons": v, "lastModified": ""}})
        if m == "addonCollectionSet": time.sleep(1); S["addons"] = b["addons"]; S["sets"] += 1; return self.say({"result": {"success": True}})
        if m == "datastoreGet": return self.say({"result": S["library"]})
        self.say({"result": {"success": True}})
http.server.ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
