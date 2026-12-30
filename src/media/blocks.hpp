// Random access to a set of remote files ("volumes") through a RAM cache of blocks, filled by a few worker threads.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>
namespace media {
using Flag = std::atomic<bool>;
struct Id { int vol, idx; bool operator<(const Id &o) const { return vol != o.vol ? vol < o.vol : idx < o.idx; } };
struct Block { int64_t at = 0; std::string data; }; // at: offset of the first byte in its volume
using BlockP = std::shared_ptr<const Block>;
class Blocks : public std::enable_shared_from_this<Blocks> {
public:
    explicit Blocks(size_t cacheBytes) : limit(cacheBytes) {}
    virtual ~Blocks() = default;
    virtual int volumes() const = 0;
    virtual std::string name(int vol) const = 0;
    virtual int64_t blockSize(int vol) = 0;
    virtual int64_t knownSize(int vol) = 0;   // -1 until something from the volume has been read
    void start(int workers);
    void stop() { stopping = true; cv.notify_all(); }
    BlockP get(Id id, const Flag &cancel);    // waits; null if it can't be had
    BlockP at(int vol, int64_t off, const Flag &cancel); // the block that holds this offset; null at the end or on failure
    void ahead(const std::vector<Id> &ids);   // what to fetch next while nobody is waiting
    int64_t read(int vol, int64_t off, void *buf, size_t n, const Flag &cancel); // fills buf unless the volume ends first; -1 on failure
    int64_t some(int vol, int64_t off, void *buf, size_t n, const Flag &cancel); // whatever is there from this offset on, as soon as there is anything; 0 at the end, -1 on failure
    virtual bool live() const { return false; } // blocks have a fixed size and can be used while they arrive
    int64_t size(int vol, const Flag &cancel);
    size_t aheadBytes() const { return limit / 2; }
    std::string failure(); void fail(const std::string &why, bool fatal);
    std::atomic<int64_t> received{0}; std::atomic<int> missing{0};
protected:
    enum Result { Ok, Bad, GiveUp }; // GiveUp: this worker can't work, leave the block to the others
    virtual Result fetch(int worker, Id id, Block &out) = 0;
    virtual void leave(int) {}
    size_t arrived(Id id, const char *d, size_t n); // adds to a block on its way; returns its size
    Flag stopping{false};
private:
    void run(int worker);
    struct Slot { BlockP b; uint64_t used; };
    std::mutex m; std::condition_variable cv; std::map<Id, Slot> cache; std::map<Id, std::string> partial; std::set<Id> inflight, bad; std::list<Id> urgent; std::vector<Id> next; std::set<Id> nextSet;
    size_t limit, total = 0; uint64_t clock = 0; int alive = 0; bool dead = false; std::string why;
};
struct Part { std::string url; int64_t bytes = -1; };
std::shared_ptr<Blocks> httpBlocks(std::vector<Part>, std::vector<std::pair<std::string, std::string>> headers, size_t cacheBytes, bool direct = false); // direct: one plain video file, given up on quickly if the server is not suitable
struct NzbFile { std::string subject, name; std::vector<std::string> ids; int64_t bytes = 0; }; // bytes: as posted, a little more than the real size
bool parseNzb(const std::string &xml, std::vector<NzbFile> &out);
struct NewsServer { std::string host, user, pass; int port = 563, connections = 4; bool tls = true; };
bool parseNewsServer(const std::string &url, NewsServer &out); // nntp(s)://user:pass@host:port/connections
std::shared_ptr<Blocks> newsBlocks(std::vector<NzbFile>, std::vector<NewsServer>, size_t cacheBytes);
bool decodeYenc(const std::string &article, Block &out, int64_t &fileSize, std::string &name); // article: raw body with dot-stuffing
}
