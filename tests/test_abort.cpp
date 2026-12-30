// Opens a stream over and over and drops it at a random moment, the way someone flicking through streams does. usage: test_abort STREAM_JSON SECONDS
#include "../src/core/http.hpp"
#include "../src/core/threads.hpp"
#include "../src/media/session.hpp"
#include <cstdio>
#include <random>
int main(int, char **v) {
    http::init(); json::Value j; if (!json::parse(v[1], j)) return 2; auto s = stremio::parseStream(j, "t"); std::mt19937 g(9); auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    double t0 = now(), worst = 0; int n = 0, opened = 0;
    while (now() - t0 < atof(v[2])) {
        auto m = std::make_shared<media::Session>(s, std::vector<std::string>(), 8u << 20); std::atomic<bool> cancel{false}; bool ok = false;
        std::thread player([&, m] { ok = m->open(cancel); std::string b(65536, 0); std::mt19937 r(7); for (int64_t o = 0; ok && m->size();) { int64_t k = m->read(o, &b[0], b.size(), cancel); if (k <= 0) break; o += k; if (m->seekable() && r() % 9 == 0) o = r() % m->size(); } });
        std::this_thread::sleep_for(std::chrono::milliseconds(g() % 250)); m->status(); double a = now(); cancel = true; m->abort(); player.join(); m.reset(); worst = std::max(worst, now() - a); n++; opened += ok;
    }
    work::wait(5000); printf("%d opened of %d, slowest close %.0f ms, threads left %zu\n", opened, n, worst * 1000, work::reap()); return worst > 1 || work::reap();
}
