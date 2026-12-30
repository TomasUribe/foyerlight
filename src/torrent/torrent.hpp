// A streaming BitTorrent client for one torrent at a time. Pieces live in a bounded RAM
// cache around the read position; nothing is written to the SD card.
// Supports magnets/metadata exchange (BEP 9/10), UDP and HTTP trackers (3/15/23), DHT lookup (5),
// peer exchange (11), the fast extension (6) encrypted peers (MSE/PE) and uTP (29).
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace bt {
struct Magnet { std::string hash; std::vector<std::string> trackers; std::string name; }; // hash: 20 raw bytes
bool parseMagnet(const std::string &uri, Magnet &out);
std::string fromHex(const std::string &hex);
struct File { std::string path; int64_t offset = 0, size = 0; };
struct Config {
    size_t cacheBytes = 256u << 20;
    int maxPeers = 40;
    bool upload = true;
    int64_t uploadLimit = 256 << 10; // bytes per second
    uint16_t port = 6881;            // 0 picks a free port
    bool dht = true;
    enum Encryption { Never, First, Fallback }; // Fallback: plain, then encrypted (started faster on a real swarm); First: the reverse
#ifdef FOYERLIGHT_TEST
    Encryption encryption = First, utp = First; // scripted emulator builds exercise the encrypted uTP path
#else
    Encryption encryption = Fallback, utp = Fallback; // utp: the same choice between TCP and uTP
#endif
    bool tcp = true, remember = true; // off only in tests; remember: use the file list and peers of the last few torrents
};
struct Request {
    std::string hash;                       // 20 raw bytes
    std::vector<std::string> trackers, peers; // peers: "ip:port"
    int fileIdx = -1;
    std::string filename, mustInclude;      // hints when fileIdx is missing
};
struct Stats {
    bool metadata = false, failed = false;
    std::string error, fileName;
    int connected = 0, unchoked = 0, encrypted = 0, utp = 0, known = 0, utpOk = 0, utpFail = 0, tcpOk = 0, tcpFail = 0, closedEarly = 0;
    double downRate = 0, upRate = 0;
    int64_t fileSize = 0, bufferedAhead = 0, downloaded = 0, uploaded = 0;
};
void waitForSessions(int ms); // before shutting the network down
std::string knownNodes(); void addKnownNodes(const std::string &); // DHT contacts that answered, 6 bytes each, so the next search starts at once
class Session {
public:
    Session(Request r, Config c);
    ~Session();
    Session(const Session &) = delete;
    // Waits until the file list is known. False if cancelled or failed.
    bool waitReady(const std::atomic<bool> &cancel);
    std::vector<File> files() const;
    int64_t size() const;               // size of the selected file
    std::string fileName() const;
    // Bytes read, 0 at end of file, -1 if cancelled or stopped.
    int64_t read(int64_t offset, void *buf, size_t n, const std::atomic<bool> &cancel);
    Stats stats() const;
private:
    struct Impl; std::shared_ptr<Impl> d;
};
}
