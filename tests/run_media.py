"""usage: run_media.py TEST_BINARY [TSAN_BINARY]"""
import concurrent.futures, json, os, random, re, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import media_rig as R
T = tempfile.TemporaryDirectory(prefix="media", dir=os.path.dirname(os.path.abspath(sys.argv[1]))); D = T.name; random.seed(5); P = lambda n: os.path.join(D, n)
movie = b"".join(random.randbytes(3000) + b"frame" * 200 for _ in range(2600)); small = random.randbytes(900000); note = b"hello\n" * 50
for n, d in (("Movie.mkv", movie), ("Sample.mkv", small), ("note.txt", note)): open(P(n), "wb").write(d)
def put(fs): [open(P(n), "wb").write(d) for n, d in fs]; return [n for n, _ in fs]
three = [("note.txt", note), ("Sample.mkv", small), ("Movie.mkv", movie)]
S = {}; S["r4"] = put(R.rar4([("Movie.mkv", movie)], 1500000, "r4")); S["old"] = put(R.rar4([("Movie.mkv", movie)], 1000000, "old", True)); S["r5"] = put(R.rar5([("Movie.mkv", movie)], 1500000, "r5")); S["many"] = put(R.rar5([("Movie.mkv", movie)], 60000, "many")); S["mix4"] = put(R.rar4(three, 2000000, "mix4")); S["mix5"] = put(R.rar5(three, 2000000, "mix5")); S["one"] = put(R.rar5(three, 0, "one"))
for n in ("r4", "old", "r5", "many", "mix4", "mix5", "one"):
    r = subprocess.run(["7z", "t", P(S[n][0])], capture_output=True, text=True); assert r.returncode == 0 and "Everything is Ok" in r.stdout, (n, r.stdout[-600:])
print("7z accepts the RAR test archives,", len(S["many"]), "volumes in the largest")
sh = lambda *a: subprocess.run(a, cwd=D, check=True, capture_output=True); F = ["note.txt", "Sample.mkv", "Movie.mkv"]
sh("zip", "-0", "stored.zip", *F); sh("zip", "-6", "packed.zip", *F); sh("zip", "-0", "-P", "x", "locked.zip", "Movie.mkv"); sh("zip", "-0", "-s", "2m", "split.zip", *F); sh("7z", "a", "-tzip", "-mx0", "-v2m", "cut.zip", *F); sh("7z", "a", "-mx1", "a.7z", *F); sh("7z", "a", "-mx1", "-v3m", "b.7z", *F); sh("tar", "cf", "a.tar", *F); sh("tar", "czf", "a.tgz", *F); sh("zip", "-0", "novideo.zip", "note.txt")
ls = lambda rx: sorted(n for n in os.listdir(D) if re.fullmatch(rx, n)); port = R.web(D); U = f"http://127.0.0.1:{port}/"; src = lambda ns, pre="": [{"url": U + pre + n} for n in ns]
hid = [(f"{random.getrandbits(60):x}", open(P(n), "rb").read()) for n in S["r5"]]; random.shuffle(hid); put(hid)
C = []; add = lambda n, s, want="Movie.mkv", srv=None, **env: C.append((n, s, want, srv, env))
for n in ("r4", "old", "r5", "many", "mix4", "mix5", "one"): add("rar " + n, {"rarUrls": src(S[n])})
add("rar listed backwards", {"rarUrls": src(S["r4"][::-1])}); add("rar scrambled names", {"rarUrls": src([n for n, _ in hid])}); add("rar tuples and redirects", {"rarUrls": [[U + "hop/" + n, 1] for n in S["r5"]]}); add("rar pick by pattern", {"rarUrls": src(S["mix5"]), "fileMustInclude": "/sample.*mkv$/i"}, "Sample.mkv"); add("rar pick by number", {"rarUrls": src(S["mix4"]), "fileIdx": 1}, "Sample.mkv")
add("rar part missing", {"rarUrls": src(S["r4"][:-2])}, "-"); add("rar middle missing", {"rarUrls": src(S["old"][:3] + S["old"][4:])}, "-"); add("rar first missing", {"rarUrls": src(S["r5"][1:])}, "-")
add("zip stored", {"zipUrls": src(["stored.zip"])}); add("zip compressed", {"zipUrls": src(["packed.zip"])}); add("zip split", {"zipUrls": src(ls(r"split\.z\d\d|split\.zip"))}); add("zip cut", {"zipUrls": src(ls(r"cut\.zip\.\d+"))}); add("zip pick compressed", {"zipUrls": src(["packed.zip"]), "fileMustInclude": ["sample"]}, "Sample.mkv")
add("7z", {"7zipUrls": src(["a.7z"])}); add("7z volumes", {"7zipUrls": src(ls(r"b\.7z\.\d+"))}); add("tar", {"tarUrls": src(["a.tar"])}); add("tgz", {"tgzUrls": src(["a.tgz"])})
for n, s in (("password", {"zipUrls": src(["locked.zip"])}), ("no video", {"zipUrls": src(["novideo.zip"])}), ("no ranges", {"zipUrls": src(["stored.zip"], "norange/")}), ("404", {"rarUrls": src(["nope.rar"])}), ("not an archive", {"rarUrls": src(["Movie.mkv"])})): add(n, s, "-")
add("direct", {"url": U + "Movie.mkv"}); add("direct after redirect", {"url": U + "hop/Movie.mkv"}); add("direct, server allows two at once", {"url": U + "two/Movie.mkv"}); add("direct, connections break", {"url": U + "cuts/Movie.mkv"})
add("direct without ranges", {"url": U + "norange/Movie.mkv"}, "-"); add("direct 404", {"url": U + "nope.mkv"}, "-"); add("direct playlist", {"url": U + "list.m3u8"}, "-"); add("direct server down", {"url": "http://127.0.0.1:1/x.mkv"}, "-"); open(P("list.m3u8"), "w").write("#EXTM3U\n" * 700000)
store = {}; nz = lambda n, fs, names=None: (open(P(n + ".nzb"), "w").write(R.post(fs, store, names=names)), U + n + ".nzb")[1]; rd = lambda k: [(n, open(P(n), "rb").read()) for n in S[k]]; par = [("x.par2", b"PAR2" * 500)]
direct = nz("direct", [("note.nfo", note), ("Movie.mkv", movie)] + par); rar = nz("rar", rd("r5") + par); r4 = nz("r4n", rd("r4") + par); hidn = nz("hid", hid); hd = nz("hd", [("a", movie)], ["9f8e7d6c5b"]); zp = nz("zp", [("m.zip", open(P("stored.zip"), "rb").read())]); two = nz("two", [("Sample.mkv", small), ("Movie.mkv", movie)])
ids = lambda n: re.findall(r">([^<>]+@test)<", open(P(n + ".nzb")).read()); d = [i for i in ids("direct") if i.split(".")[1] == "1"]
crt = R.cert(D); A = "me%40x:p%3Aw%2F1@"; good = f"nntp://{A}127.0.0.1:{R.news(store)}/4"; tls = f"nntps://{A}localhost:{R.news(store, tls=crt)}/4"; half = f"nntp://{A}127.0.0.1:{R.news(store, gone=set(ids('rar')[::2]))}/4"; hole = f"nntp://{A}127.0.0.1:{R.news(store, gone={d[4], d[9]})}/4"; many = f"nntp://{A}127.0.0.1:{R.news(store, gone=set(d[2:]))}/4"; head = f"nntp://{A}127.0.0.1:{R.news(store, gone={d[0]})}/4"; few = f"nntp://{A}127.0.0.1:{R.news(store, limit=2)}/8"; drop = f"nntp://{A}127.0.0.1:{R.news(store, hang=3)}/3"
u = lambda x, *s, **k: {"nzbUrl": x, "servers": list(s), **k}
add("news direct", u(direct, good)); add("news own server", {"nzbUrl": direct}, srv=good); add("news over TLS", u(rar, tls), FOYERLIGHT_CA=crt[0]); add("news TLS, unknown certificate", u(rar, tls), "-"); add("news rar4", u(r4, good)); add("news scrambled rar", u(hidn, good)); add("news scrambled video", u(hd, good)); add("news zip", u(zp, good)); add("news pick", u(two, good, fileMustInclude="/sample/i"), "Sample.mkv")
add("news second server fills in", u(rar, half, good)); add("news connection limit", u(rar, few)); add("news drops connections", u(rar, drop)); add("news two parts gone", u(direct, hole), GAPS="1"); add("news nearly all gone", u(direct, many), "-"); add("news start gone", u(direct, head), "-"); add("news wrong login", u(direct, good.replace("p%3A", "q")), "-"); add("news no server", {"nzbUrl": direct}, "-"); add("news server down", u(direct, "nntp://127.0.0.1:1/2"), "-")
def run(b, c):
    n, s, want, srv, env = c; a = [b, json.dumps(s), want if want == "-" else P(want)] + ([srv] if srv else [])
    try: r = subprocess.run(a, capture_output=True, text=True, timeout=100, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0", **env})
    except subprocess.TimeoutExpired: return n, 99, "TIMED OUT", ""
    return n, r.returncode, r.stdout.strip(), r.stderr
bad = 0; jobs = []
with concurrent.futures.ThreadPoolExecutor(6) as ex:
    fz = ex.submit(lambda: subprocess.run([sys.argv[1], D], capture_output=True, text=True, timeout=300, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0:allocator_may_return_null=1"}))
    for c in C: jobs.append(("", ex.submit(run, sys.argv[1], c)))
    if len(sys.argv) > 2:
        for c in C:
            if c[0] in ("rar r5", "rar scrambled names", "7z", "zip compressed", "news over TLS", "news second server fills in", "news drops connections", "news two parts gone", "news server down", "direct", "direct, connections break"): jobs.append(("threads: ", ex.submit(run, sys.argv[2], c)))
    for tag, j in jobs:
        n, rc, out, err = j.result(); san = "Sanitizer" in err or "runtime error" in err; print(("FAIL " if rc or san else "     ") + tag + n + ": " + out.replace("\n", " | "))
        if rc or san: bad += 1; print("       " + "\n       ".join(err.strip().split("\n")[-6 if not san else 0:][:30]))
    f = fz.result(); print(f.stdout.strip()); 
    if f.returncode: bad += 1; print(f.stderr[-2500:])
print("ALL PASSED" if not bad else f"{bad} FAILED"); sys.exit(bool(bad))
