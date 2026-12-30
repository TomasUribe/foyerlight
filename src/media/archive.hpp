// Finds the video inside RAR, ZIP, TAR and other archives, and says where its bytes are.
#pragma once
#include "blocks.hpp"
#include <functional>
namespace media {
struct Piece { int64_t at; int vol; int64_t off, len; }; // file offset -> place in a volume
struct Entry { std::string name; int64_t size = 0; std::vector<Piece> pieces; bool plain = true, locked = false, complete = false; }; // plain: stored without compression
struct Wish { int idx = -1; std::vector<std::string> must; std::string filename; bool any() const { return idx >= 0 || !must.empty(); } };
bool isVideo(const std::string &name);
bool matches(const std::string &name, const std::string &pattern); // a "/regex/i", or plain text
int choose(const std::vector<Entry> &, const Wish &);              // -1: nothing suitable
std::string volumeKey(const std::string &name);                    // sorts x.rar, x.r00, x.r01 and x.part2.rar, x.part10.rar correctly
std::string volumeBase(const std::string &name);                   // "" when the name isn't an archive volume
class Volumes { // the volumes one after the other, in the right order
public:
    Volumes(std::shared_ptr<Blocks> b, std::vector<int> order, const Flag &cancel) : b(std::move(b)), order(std::move(order)), cancel(cancel) {}
    std::shared_ptr<Blocks> b; std::vector<int> order; const Flag &cancel;
    int count() const { return int(order.size()); }
    int64_t readVol(int i, int64_t off, void *p, size_t n) const { return b->read(order[size_t(i)], off, p, n, cancel); }
    int64_t sizeVol(int i) const { return b->size(order[size_t(i)], cancel); }
    bool locate(int64_t at, int &i, int64_t &off);  // false past the end or on failure
    int64_t total();                                // -1 on failure
    int64_t read(int64_t at, void *p, size_t n);
private:
    std::vector<int64_t> starts{0}; bool reach(size_t i);
};
enum class Kind { None, Rar, Zip, Tar, Other };
Kind sniff(const std::string &head);
// These fill `out`, or set err. `step` reports progress for the screen.
bool readRar(Volumes &, const Wish &, std::vector<Entry> &out, int &chosen, std::string &err, const std::function<void(const std::string &)> &step);
bool readZip(Volumes &, std::vector<Entry> &out, std::string &err);
bool readTar(Volumes &, std::vector<Entry> &out, std::string &err);
class Unpacker { // compressed archives, front to back only (libarchive)
public:
    Unpacker(std::shared_ptr<Volumes> v);
    ~Unpacker();
    bool open(const Wish &, std::string &err); // finds the entry, then starts it
    int64_t read(void *p, size_t n);           // 0 at the end, -1 on failure
    std::string name; int64_t size = 0; std::string error;
private:
    bool begin(); std::shared_ptr<Volumes> v; void *a = nullptr; int64_t pos = 0; BlockP hold; int64_t left = 0;
    friend struct Calls;
};
}
