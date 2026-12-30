#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace http {
struct Response {
    long status = 0;      // 0 when the request never completed
    std::string body, error;
    bool ok() const { return status >= 200 && status < 300; }
};
void init();
// Blocking; call from worker threads. `cancel` aborts the transfer when it becomes true.
Response get(const std::string &url, long timeoutSec = 20, size_t maxBytes = 16u << 20, const std::atomic<bool> *cancel = nullptr);
Response postJson(const std::string &url, const std::string &body, long timeoutSec = 20);
std::string escape(const std::string &s); // percent-encode like encodeURIComponent
std::string unescape(const std::string &s);
void trust(void *curlHandle);             // PC tests can name an extra certificate file
using Sink = std::function<bool(const char *, size_t)>; // gets the bytes as they arrive; false stops the transfer
class Ranger { // one kept-open connection that reads pieces of files
public:
    ~Ranger();
    // HTTP status, or 0 with err set. total: size of the whole file when the server tells
    long get(const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers, int64_t off, int64_t len, const std::atomic<bool> &cancel, const Sink &out, int64_t &total, std::string &err);
    long status() const; // of the answer being received
    int64_t whole = -1;  // size of the file, known once data arrives
    std::string landed; // where redirects ended
private:
    void *h = nullptr;
};
}
