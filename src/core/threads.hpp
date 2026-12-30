// Threads that may outlive the object that started them, so closing a stream never waits for the network.
// The Switch runtime has no pthread_detach, so finished threads are joined later instead.
#pragma once
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
namespace work {
struct Worker { std::thread t; std::shared_ptr<std::atomic<bool>> done; };
inline std::mutex &gate() { static auto *m = new std::mutex; return *m; }
inline std::vector<Worker> &all() { static auto *w = new std::vector<Worker>; return *w; } // never destroyed: a stuck thread must not abort the exit
inline size_t reap() {
    std::lock_guard<std::mutex> g(gate()); auto &w = all();
    for (size_t i = 0; i < w.size();) { if (*w[i].done) { w[i].t.join(); w.erase(w.begin() + long(i)); } else i++; }
    return w.size();
}
template <class F> void spawn(F f) {
    reap(); auto done = std::make_shared<std::atomic<bool>>(false); std::thread t([f, done] { f(); *done = true; });
    std::lock_guard<std::mutex> g(gate()); all().push_back({std::move(t), done});
}
inline void wait(int ms) { for (; reap() && ms > 0; ms -= 20) std::this_thread::sleep_for(std::chrono::milliseconds(20)); } // before shutting the network down
}
