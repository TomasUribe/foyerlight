#include "player.hpp"
#include "../core/json.hpp"
#include "../core/threads.hpp"
#include <SDL.h>
#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cstring>
#ifndef NO_MPV
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <mpv/stream_cb.h>
struct TorrentIo { // one open stream; holds the session alive while mpv's threads use it
    std::shared_ptr<bt::Session> s; std::shared_ptr<std::atomic<bool>> cancel; std::atomic<bool> closed{false}; int64_t pos = 0;
    static int open(void *u, char *, mpv_stream_cb_info *i) {
        auto *p = static_cast<Player *>(u); auto s = p->session; auto c = p->cancel; auto f = p->files;
        if (f) { // RAR, ZIP and Usenet
            struct Io { std::shared_ptr<media::Session> s; std::shared_ptr<std::atomic<bool>> cancel; int64_t pos = 0; };
            if (!f->open(*c)) return MPV_ERROR_LOADING_FAILED;
            i->cookie = new Io{f, c, 0};
            i->read_fn = [](void *k, char *b, uint64_t n) -> int64_t { auto *t = static_cast<Io *>(k); int64_t r = t->s->read(t->pos, b, size_t(n), *t->cancel); if (r > 0) t->pos += r; return r; };
            if (f->seekable()) i->seek_fn = [](void *k, int64_t o) -> int64_t { auto *t = static_cast<Io *>(k); if (o < 0 || o > t->s->size()) return MPV_ERROR_GENERIC; return t->pos = o; };
            i->size_fn = [](void *k) -> int64_t { return static_cast<Io *>(k)->s->size(); };
            i->close_fn = [](void *k) { delete static_cast<Io *>(k); };
            return 0;
        }
        if (!s || !s->waitReady(*c)) return MPV_ERROR_LOADING_FAILED;
        auto *io = new TorrentIo; io->s = s; io->cancel = c; i->cookie = io;
        i->read_fn = [](void *k, char *b, uint64_t n) -> int64_t { auto *t = static_cast<TorrentIo *>(k); int64_t r = t->s->read(t->pos, b, size_t(n), *t->cancel); if (r > 0) t->pos += r; return r; };
        i->seek_fn = [](void *k, int64_t o) -> int64_t { auto *t = static_cast<TorrentIo *>(k); if (o < 0 || o > t->s->size()) return MPV_ERROR_GENERIC; return t->pos = o; };
        i->size_fn = [](void *k) -> int64_t { return static_cast<TorrentIo *>(k)->s->size(); };
        i->close_fn = [](void *k) { delete static_cast<TorrentIo *>(k); };
        return 0;
    }
};
struct SubtitleIo { // a downloaded subtitle file, served from memory
    std::shared_ptr<const std::string> t; size_t pos = 0;
    static int open(void *u, char *uri, mpv_stream_cb_info *i) {
        auto *p = static_cast<Player *>(u); const char *n = strstr(uri, "://"); size_t k = n ? size_t(atoi(n + 3)) : 0; std::lock_guard<std::mutex> g(p->subGate); if (!n || k >= p->subTexts.size()) return MPV_ERROR_LOADING_FAILED;
        i->cookie = new SubtitleIo{p->subTexts[k]};
        i->read_fn = [](void *c, char *b, uint64_t n) -> int64_t { auto *s = static_cast<SubtitleIo *>(c); size_t m = std::min(size_t(n), s->t->size() - s->pos); memcpy(b, s->t->data() + s->pos, m); s->pos += m; return int64_t(m); };
        i->seek_fn = [](void *c, int64_t o) -> int64_t { auto *s = static_cast<SubtitleIo *>(c); if (o < 0 || size_t(o) > s->t->size()) return MPV_ERROR_GENERIC; s->pos = size_t(o); return o; };
        i->size_fn = [](void *c) -> int64_t { return int64_t(static_cast<SubtitleIo *>(c)->t->size()); };
        i->close_fn = [](void *c) { delete static_cast<SubtitleIo *>(c); };
        return 0;
    }
};
static const uint64_t SUBTITLE = 7; // marks replies to sub-add
#define M static_cast<mpv_handle *>(mpv)
#define R static_cast<mpv_render_context *>(ctx)
bool Player::init(const PlayerOptions &o, std::string &err) {
    opt = o; if (mpv) return true;
    setlocale(LC_NUMERIC, "C"); mpv = mpv_create(); if (!mpv) { err = "The video player could not start"; return false; }
    auto set = [&](const char *k, const std::string &v) { int r = mpv_set_option_string(M, k, v.c_str()); if (r < 0) fprintf(stderr, "mpv option %s=%s: %s\n", k, v.c_str(), mpv_error_string(r)); };
    set("config", "no"); set("vo", "libmpv"); set("idle", "yes"); set("input-default-bindings", "no"); set("osd-level", "0"); set("terminal", "yes"); set("msg-level", "all=warn,vd=info");
    set("profile", "fast"); set("hwdec", o.hwdec ? "nvtegra-copy" : "no"); set("hwdec-codecs", "h264,hevc,vp8,vp9,vc1,mpeg2video"); set("vd-lavc-threads", "3");
    // Every frame is shown for a whole number of screen refreshes in a steady pattern, and the sound is stretched by a hair to match.
    set("video-sync", "display-resample"); set("display-fps-override", "60"); set("interpolation", o.blend ? "yes" : "no"); set("tscale", "oversample");
    set("vd-queue-enable", o.small ? "no" : "yes"); set("vd-queue-max-samples", "8"); set("vd-queue-max-bytes", std::to_string(128 << 20)); // decoded ahead, so one hard frame doesn't show
    set("demuxer-lavf-analyzeduration", "2"); set("audio-buffer", "0.3"); set("framedrop", "decoder+vo");
    set("cache", "yes"); set("demuxer-max-bytes", std::to_string(o.demuxCache)); set("demuxer-max-back-bytes", std::to_string(o.demuxCache / 4)); set("demuxer-readahead-secs", "60"); set("cache-pause-initial", "yes"); set("cache-pause-wait", "1"); set("network-timeout", "40");
    for (auto k : {"cache-on-disk", "gpu-shader-cache", "icc-cache", "save-position-on-quit", "resume-playback"}) set(k, "no"); // nothing about a video ever goes to the SD card
    set("sub-auto", "no"); set("sub-font-provider", "none"); set("sub-font", "DejaVu Sans");
#ifdef __SWITCH__
    set("sub-fonts-dir", "romfs:/fonts");
#else
    set("sub-fonts-dir", "romfs/fonts");
#endif
    set("sub-font-size", std::to_string(o.subSize)); set("slang", o.subLang); set("alang", o.audioLang); set("audio-channels", "stereo"); set("keep-open", "yes");
    if (mpv_initialize(M) < 0) { err = "The video player could not start"; mpv_terminate_destroy(M); mpv = nullptr; return false; }
    mpv_stream_cb_add_ro(M, "foyerlight", this, TorrentIo::open); mpv_stream_cb_add_ro(M, "foyersub", this, SubtitleIo::open);
    mpv_opengl_init_params gl{[](void *, const char *n) { return SDL_GL_GetProcAddress(n); }, nullptr};
    mpv_render_param p[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)}, {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl}, {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_context *rc = nullptr; int r = mpv_render_context_create(&rc, M, p);
    if (r < 0) { err = std::string("Video output failed: ") + mpv_error_string(r); mpv_terminate_destroy(M); mpv = nullptr; return false; }
    ctx = rc;
    for (auto k : {"time-pos", "duration", "demuxer-cache-time"}) mpv_observe_property(M, 0, k, MPV_FORMAT_DOUBLE);
    for (auto k : {"pause", "paused-for-cache", "eof-reached", "seeking"}) mpv_observe_property(M, 0, k, MPV_FORMAT_FLAG);
    mpv_observe_property(M, 0, "frame-drop-count", MPV_FORMAT_INT64);
    for (auto k : {"track-list", "hwdec-current", "video-codec"}) mpv_observe_property(M, 0, k, MPV_FORMAT_STRING);
    return true;
}
void Player::shutdown() { forget(); stop(); if (ctx) mpv_render_context_free(R); if (mpv) mpv_terminate_destroy(M); ctx = mpv = nullptr; }
static void setList(mpv_handle *h, const char *name, const std::vector<std::string> &v) {
    std::vector<mpv_node> n(v.size()); for (size_t i = 0; i < v.size(); i++) { n[i].format = MPV_FORMAT_STRING; n[i].u.string = const_cast<char *>(v[i].c_str()); }
    mpv_node_list l{int(n.size()), n.data(), nullptr}; mpv_node root; root.format = MPV_FORMAT_NODE_ARRAY; root.u.list = &l; mpv_set_property(h, name, MPV_FORMAT_NODE, &root);
}
static bool playlist(const std::string &u) { std::string p = u.substr(0, u.find_first_of("?#")); for (auto &c : p) c = char(tolower((unsigned char)c)); auto ends = [&](const char *e) { size_t n = strlen(e); return p.size() >= n && p.compare(p.size() - n, n, e) == 0; }; return ends(".m3u8") || ends(".m3u") || ends(".mpd"); }
static double clockNow() { return double(SDL_GetPerformanceCounter()) / double(SDL_GetPerformanceFrequency()); }
static std::string keyOf(const stremio::Stream &s) { return std::to_string(s.kind) + "|" + s.url + "|" + s.infoHash + "|" + std::to_string(s.fileIdx) + "|" + s.filename + "|" + (s.parts.empty() ? "" : s.parts[0].first); }
// Sets up the reader for this stream. Leaves both readers empty when FFmpeg has to open the address itself.
bool Player::source(const stremio::Stream &s, Source &o, std::string &err) {
    o = Source(); o.key = keyOf(s); o.cancel = std::make_shared<std::atomic<bool>>(false);
    if (s.kind == stremio::Stream::Torrent) {
        bt::Request r; r.trackers = s.trackers; r.fileIdx = s.fileIdx; r.filename = s.filename; r.mustInclude = s.fileMustInclude;
        if (!s.infoHash.empty()) r.hash = bt::fromHex(s.infoHash); else { bt::Magnet m; if (bt::parseMagnet(s.url, m)) { r.hash = m.hash; r.trackers = m.trackers; } }
        if (r.hash.size() != 20) { err = "This torrent link is not valid"; return false; }
        bt::Config c; c.cacheBytes = opt.torrentCache; c.upload = opt.upload; c.maxPeers = opt.peers; o.session = std::make_shared<bt::Session>(r, c);
    } else if (s.kind == stremio::Stream::Archive || s.kind == stremio::Stream::Usenet) o.files = std::make_shared<media::Session>(s, newsServers, opt.torrentCache);
    else if (s.kind == stremio::Stream::Url && s.url.compare(0, 4, "http") == 0 && !playlist(s.url)) o.files = std::make_shared<media::Session>(s, newsServers, size_t(opt.small ? 16 : 64) << 20);
    return true;
}
void Player::prepare(const stremio::Stream &s) {
    if (opt.small || !mpv || ahead.key == keyOf(s)) return;
    forget(); std::string e; if (!source(s, ahead, e)) return;
    if (auto f = ahead.files) { auto c = ahead.cancel; work::spawn([f, c] { try { char b[1024]; if (f->open(*c)) f->read(0, b, sizeof b, *c); } catch (const std::exception &x) { fprintf(stderr, "next stream: %s\n", x.what()); } }); }
}
void Player::forget() { if (ahead.cancel) *ahead.cancel = true; if (ahead.files) ahead.files->abort(); ahead = Source(); }
void Player::load(const std::string &target, double start) {
    mpv_set_property_string(M, "start", start > 5 ? std::to_string(int(start)).c_str() : "none");
    const char *cmd[] = {"loadfile", target.c_str(), nullptr}; mpv_command_async(M, 0, cmd);
}
bool Player::fallBack() { // our own reader could not go on: let FFmpeg try the same address
    if (!direct || !files || plain.empty()) return false;
    fprintf(stderr, "playback: handing this link to FFmpeg (%s)\n", files->status().error.c_str()); why = files->status().error; if (why.find("plain video") != std::string::npos || why.find("in pieces") != std::string::npos) why.clear(); *cancel = true; files->abort(); files.reset(); cancel.reset(); direct = false; buffering = true; ended = failed = false; load(plain, pos); return true;
}
bool Player::play(const stremio::Stream &s, const std::string &url, double start, std::string &err) {
    stop(); if (!mpv) { err = "The video player is not running"; return false; }
    pos = start; dur = cached = subDelay = 0; dropped = 0; paused = ended = failed = started = subFailed = false; { std::lock_guard<std::mutex> g(subGate); subTexts.clear(); } buffering = true; error.clear(); tracks.clear(); codec.clear(); decoder.clear();
    std::string target = url.empty() ? s.url : url;
    began = clockNow(); opened = stallAt = stalled = 0; stalls = 0; direct = false; why.clear(); plain = target; mpv_set_property_string(M, "cache-pause-wait", "1");
    if (url.empty()) {
        Source o; bool warm = ahead.key == keyOf(s) && !(ahead.files && ahead.files->status().failed);
        if (warm) { o = ahead; ahead = Source(); } else { forget(); if (!source(s, o, err)) return false; }
        fprintf(stderr, "playback: %s%s\n", o.session ? "torrent" : !o.files ? "stream for FFmpeg" : s.kind == stremio::Stream::Url ? "direct link" : "archive", warm ? ", prepared earlier" : "");
        if (o.session || o.files) { cancel = o.cancel; session = o.session; files = o.files; direct = s.kind == stremio::Stream::Url; target = session ? "foyerlight://torrent" : "foyerlight://files"; }
    } else forget();
    std::vector<std::string> h; std::string ua, ref;
    for (auto &x : s.headers) { std::string k = x.first; for (auto &c : k) c = char(tolower(c)); if (k == "user-agent") ua = x.second; else if (k == "referer") ref = x.second; else h.push_back(x.first + ": " + x.second); }
    setList(M, "http-header-fields", h); mpv_set_property_string(M, "user-agent", ua.empty() ? "Foyerlight/0.3" : ua.c_str()); mpv_set_property_string(M, "referrer", ref.c_str());
    mpv_set_property_string(M, "sub-delay", "0"); mpv_set_property_string(M, "sid", "auto"); mpv_set_property_string(M, "aid", "auto");
    int f = 0; mpv_set_property(M, "pause", MPV_FORMAT_FLAG, &f);
    load(target, start); active = true; return true;
}
void Player::stop() {
    if (cancel) *cancel = true;
    if (files) files->abort();
    if (mpv && active) { const char *cmd[] = {"stop", nullptr}; mpv_command(M, cmd); for (mpv_event *e; (e = mpv_wait_event(M, 0))->event_id != MPV_EVENT_NONE;) {} }
    session.reset(); files.reset(); cancel.reset(); active = false;
}
void Player::pump() {
    if (!mpv) return;
    for (mpv_event *e; (e = mpv_wait_event(M, 0))->event_id != MPV_EVENT_NONE;) {
        if (e->event_id == MPV_EVENT_FILE_LOADED) { started = true; if (!opened) opened = clockNow() - began; }
        else if (e->event_id == MPV_EVENT_PLAYBACK_RESTART) { buffering = false; if (opened > 0) { fprintf(stderr, "playback: file open after %.1f s, first picture after %.1f s\n", opened, clockNow() - began); opened = -1; } }
        else if (e->event_id == MPV_EVENT_COMMAND_REPLY && e->reply_userdata == SUBTITLE) { if (e->error < 0) { fprintf(stderr, "subtitles: %s\n", mpv_error_string(e->error)); subFailed = true; } }
        else if (e->event_id == MPV_EVENT_END_FILE) {
            auto *x = static_cast<mpv_event_end_file *>(e->data);
            if (x->reason == MPV_END_FILE_REASON_ERROR && active) { if (fallBack()) continue; failed = true; error = mpv_error_string(x->error); if (session && session->stats().failed) error = session->stats().error; if (files && files->status().failed) error = files->status().error; if (!files && !session && !why.empty()) error = why; }
            else if (x->reason == MPV_END_FILE_REASON_EOF) ended = true;
        } else if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto *p = static_cast<mpv_event_property *>(e->data); std::string n = p->name;
            if (p->format == MPV_FORMAT_DOUBLE) { double v = *static_cast<double *>(p->data); if (n == "time-pos") pos = v; else if (n == "duration") dur = v; else cached = v; }
            else if (p->format == MPV_FORMAT_INT64) dropped = *static_cast<int64_t *>(p->data);
            else if (p->format == MPV_FORMAT_FLAG) { bool v = *static_cast<int *>(p->data); if (n == "pause") paused = v; else if (n == "eof-reached") { ended = v && started; if (ended && files && files->status().failed) fallBack(); }
                else if (n == "paused-for-cache" && started && opened < 0 && v != (stallAt > 0) && (stallAt > 0 || clockNow() - seekAt > 10)) { // ran dry while playing: collect more before going on each time
                    if (v) { stallAt = clockNow(); stalls++; buffering = true; mpv_set_property_string(M, "cache-pause-wait", stalls > 1 ? "6" : "3"); } else { stalled += clockNow() - stallAt; stallAt = 0; buffering = false; }
                } else if (v) buffering = true; else if (started) buffering = false; }
            else if (p->format == MPV_FORMAT_STRING) {
                std::string v = *static_cast<char **>(p->data);
                if (n == "hwdec-current") decoder = v; else if (n == "video-codec") codec = v;
                else { json::Value l; json::parse(v, l); tracks.clear(); for (auto &t : l.items()) if (!t["albumart"].boolean()) tracks.push_back({int(t["id"].num()), t["type"].str(), t["title"].str(), t["lang"].str(), t["selected"].boolean()}); }
            }
        }
    }
}
void Player::render(int w, int h) { if (!ctx) return; mpv_opengl_fbo f{0, w, h, 0}; int flip = 1, block = 0; mpv_render_param p[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &f}, {MPV_RENDER_PARAM_FLIP_Y, &flip}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block}, {MPV_RENDER_PARAM_INVALID, nullptr}}; mpv_render_context_render(R, p); }
void Player::swapped() { if (ctx) mpv_render_context_report_swap(R); }
void Player::togglePause() { int f = !paused; mpv_set_property_async(M, 0, "pause", MPV_FORMAT_FLAG, &f); }
void Player::seekTo(double s) { seekAt = clockNow(); mpv_set_property_string(M, "cache-pause-wait", "1"); std::string t = std::to_string(std::max(0.0, s)); const char *c[] = {"seek", t.c_str(), "absolute+keyframes", nullptr}; mpv_command_async(M, 0, c); pos = s; ended = false; }
void Player::setTrack(const std::string &type, int id) { std::string v = id ? std::to_string(id) : "no"; mpv_set_property_string(M, type == "sub" ? "sid" : "aid", v.c_str()); }
void Player::addSubtitle(const std::string &text, const std::string &t, const std::string &l) {
    std::string u; { std::lock_guard<std::mutex> g(subGate); u = "foyersub://" + std::to_string(subTexts.size()); subTexts.push_back(std::make_shared<const std::string>(text)); }
    const char *c[] = {"sub-add", u.c_str(), "select", t.c_str(), l.c_str(), nullptr}; mpv_command_async(M, SUBTITLE, c);
}
std::string Player::timing() {
    std::string s; if (!mpv) return s;
    for (auto k : {"container-fps", "frame-drop-count", "decoder-frame-drop-count", "vo-delayed-frame-count", "mistimed-frame-count", "display-sync-active", "vsync-ratio", "vsync-jitter", "estimated-display-fps", "audio-speed-correction", "video-params/w", "video-params/h", "video-params/pixelformat", "video-codec", "hwdec-current", "video-bitrate"}) { char *v = mpv_get_property_string(M, k); s += std::string(s.empty() ? "" : ", ") + k + " " + (v ? v : "-"); mpv_free(v); }
    char b[80]; snprintf(b, sizeof b, "; ran dry %d times, %.1f s in all", stalls, stalled); return s + b;
}
void Player::liftSubtitles(bool up) { if (up == lifted) return; lifted = up; mpv_set_property_string(M, "sub-pos", up ? "78" : "100"); }
void Player::setSubDelay(double s) { subDelay = s; mpv_set_property_async(M, 0, "sub-delay", MPV_FORMAT_DOUBLE, &s); }
#else // PC preview build: no video, only the interface around it
#include <GLES3/gl3.h>
bool Player::init(const PlayerOptions &o, std::string &) { opt = o; return true; }
void Player::shutdown() {}
bool Player::play(const stremio::Stream &, const std::string &, double s, std::string &) { active = started = true; buffering = false; pos = std::max(s, 754.0); dur = 5400; cached = pos + 240; tracks = {{1, "audio", "", "eng", true}, {1, "sub", "", "spa", false}}; return true; }
void Player::stop() { active = false; }
void Player::prepare(const stremio::Stream &) {}
void Player::forget() {}
void Player::pump() {}
void Player::render(int, int) { glDisable(GL_SCISSOR_TEST); glClearColor(.1f, .12f, .16f, 1); glClear(GL_COLOR_BUFFER_BIT); }
void Player::swapped() {}
void Player::togglePause() { paused = !paused; }
void Player::seekTo(double s) { pos = s; }
void Player::setTrack(const std::string &, int) {}
void Player::addSubtitle(const std::string &, const std::string &, const std::string &) {}
std::string Player::timing() { return "no video"; }
void Player::liftSubtitles(bool) {}
void Player::setSubDelay(double s) { subDelay = s; }
#endif
