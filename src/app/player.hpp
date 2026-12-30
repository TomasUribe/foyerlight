// Video playback: libmpv rendering into the app's GL context, fed by URLs or the torrent engine.
#pragma once
#include "../core/stremio.hpp"
#include "../media/session.hpp"
#include "../torrent/torrent.hpp"
#include <atomic>
#include <memory>
#include <string>
#include <vector>
struct Track { int id; std::string type, title, lang; bool selected; };
struct PlayerOptions { size_t torrentCache, demuxCache; bool upload; int peers; std::string subLang, audioLang; int subSize; bool hwdec; };
class Player {
public:
    bool init(const PlayerOptions &, std::string &err);
    void shutdown();
    bool play(const stremio::Stream &, const std::string &url, double startSec, std::string &err); // url overrides torrents when set
    void stop();
    void pump();                    // handle mpv events; call every frame
    void render(int fbW, int fbH);
    void swapped();
    void togglePause(); void seekTo(double sec); void setTrack(const std::string &type, int id); void addSubtitle(const std::string &url, const std::string &title, const std::string &lang);
    void setSubDelay(double sec);
    void liftSubtitles(bool up);    // keep them clear of the on-screen controls
    bool active = false, paused = false, buffering = true, ended = false, failed = false, started = false;
    double pos = 0, dur = 0, cached = 0, subDelay = 0; std::string error, codec, decoder; std::vector<Track> tracks;
    std::vector<std::string> newsServers;    // the user's own, tried after the ones an addon names
    bool archive() const { return bool(files); }
    bool canSeek() const { return !files || !files->status().ready || files->seekable(); }
    media::Status archiveStatus() const { return files ? files->status() : media::Status(); }
    bool torrent() const { return bool(session); }
    bt::Stats torrentStats() const { return session ? session->stats() : bt::Stats(); }
private:
    bool lifted = false; PlayerOptions opt{}; void *mpv = nullptr, *ctx = nullptr;
    std::shared_ptr<media::Session> files; std::shared_ptr<bt::Session> session; std::shared_ptr<std::atomic<bool>> cancel;
    friend struct TorrentIo;
};
