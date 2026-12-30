// Video playback: libmpv rendering into the app's GL context, fed by URLs or the torrent engine.
#pragma once
#include "../core/stremio.hpp"
#include "../media/session.hpp"
#include "../torrent/torrent.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
struct Track { int id; std::string type, title, lang; bool selected; };
struct PlayerOptions { size_t torrentCache, demuxCache; bool upload; int peers; std::string subLang, audioLang; int subSize; bool hwdec, blend, small; }; // small: applet mode, little memory
class Player {
public:
    bool init(const PlayerOptions &, std::string &err);
    void shutdown();
    bool play(const stremio::Stream &, const std::string &url, double startSec, std::string &err); // url overrides torrents when set
    void prepare(const stremio::Stream &);   // start loading what will probably be played next
    void forget();                           // drop what prepare started
    void stop();
    void pump();                    // handle mpv events; call every frame
    void render(int fbW, int fbH);
    void swapped();
    void togglePause(); void seekTo(double sec); void setTrack(const std::string &type, int id); void addSubtitle(const std::string &text, const std::string &title, const std::string &lang); // the file itself, already downloaded
    void setSubDelay(double sec);
    void liftSubtitles(bool up);    // keep them clear of the on-screen controls
    bool active = false, paused = false, buffering = true, ended = false, failed = false, started = false, subFailed = false;
    double pos = 0, dur = 0, cached = 0, subDelay = 0; std::string error, codec, decoder; std::vector<Track> tracks; int64_t dropped = 0;
    std::string timing();            // mpv's own frame counters, for the log
    std::vector<std::string> newsServers;    // the user's own, tried after the ones an addon names
    bool archive() const { return files && !direct; }
    bool straight() const { return files && direct; } // a plain link, read by the app itself
    bool canSeek() const { return !files || !files->status().ready || files->seekable(); }
    media::Status archiveStatus() const { return files ? files->status() : media::Status(); }
    bool torrent() const { return bool(session); }
    bt::Stats torrentStats() const { return session ? session->stats() : bt::Stats(); }
private:
    bool lifted = false; PlayerOptions opt{}; void *mpv = nullptr, *ctx = nullptr;
    struct Source { std::string key; std::shared_ptr<media::Session> files; std::shared_ptr<bt::Session> session; std::shared_ptr<std::atomic<bool>> cancel; }; Source ahead; bool direct = false; std::string why, plain; // plain: the address to hand to FFmpeg if reading it ourselves fails
    bool source(const stremio::Stream &, Source &, std::string &err); void load(const std::string &target, double start); bool fallBack(); int stalls = 0; double seekAt = 0, began = 0, opened = 0, stallAt = 0, stalled = 0;
    std::shared_ptr<media::Session> files; std::shared_ptr<bt::Session> session; std::shared_ptr<std::atomic<bool>> cancel;
    std::mutex subGate; std::vector<std::shared_ptr<const std::string>> subTexts; // read by mpv through foyersub://N
    friend struct TorrentIo; friend struct SubtitleIo;
};
