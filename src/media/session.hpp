// One archive or Usenet stream, read like a file. Nothing is written to the SD card.
#pragma once
#include "../core/stremio.hpp"
#include <atomic>
#include <memory>
#include <string>
#include <vector>
namespace media {
struct Status { bool ready = false, failed = false; std::string error, step; double rate = 0; int missing = 0; };
class Session {
public:
    Session(const stremio::Stream &, const std::vector<std::string> &newsServers, size_t cacheBytes);
    ~Session();
    Session(const Session &) = delete;
    void abort();                                // makes open and read return soon
    bool open(const std::atomic<bool> &cancel);  // blocking; false with status().error set
    int64_t size() const; bool seekable() const; std::string name() const;
    int64_t read(int64_t off, void *buf, size_t n, const std::atomic<bool> &cancel); // 0 at the end, -1 on failure
    Status status();
private:
    struct Impl; std::unique_ptr<Impl> d;
};
}
