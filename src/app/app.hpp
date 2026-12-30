#pragma once
#include "../core/stremio.hpp"
#include "gfx.hpp"
#include "platform.hpp"
#include "player.hpp"
#include <condition_variable>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using namespace stremio;
constexpr Color BG = rgb(0x0B1015), PANEL = rgb(0x151D26), PANEL2 = rgb(0x1F2A35), INK = rgb(0xEEF2F5), DIM = rgb(0x93A4B2), AMBER = rgb(0xFFB547), TEAL = rgb(0x45C4B4), RED = rgb(0xFF7A6B), DARK = rgb(0x17120A);

// Background work. `work` runs on a worker thread; `done` runs on the main thread, and only if `alive` still exists.
class Jobs {
public:
    void start(int n); void stop(); void drain();
    void run(std::weak_ptr<void> alive, std::function<void()> work, std::function<void()> done);
private:
    struct Job { std::weak_ptr<void> alive; std::function<void()> work, done; };
    std::vector<std::thread> threads; std::mutex m; std::condition_variable cv; std::deque<Job> todo, ready; bool quit = false;
};
class Images {
public:
    void start(); void stop();
    bool draw(const std::string &url, Rect r, float radius = 0, float alpha = 1, bool whole = false); // whole: fit inside instead of cropping. False while loading or unavailable
    void upload(); // once per frame
private:
    struct Item { unsigned tex = 0; int w = 0, h = 0; bool failed = false; uint64_t used = 0; float shown = 0; };
    std::map<std::string, Item> items; std::vector<std::thread> threads; std::mutex m; std::condition_variable cv;
    struct Want { std::string url; int w, h; }; std::deque<Want> wants; std::deque<std::pair<std::string, Pixels>> decoded; bool quit = false; uint64_t frame = 1;
};
struct Settings { bool upload = true, hwdec = true, blend = false; int peers = 40, subSize = 44; std::string subLang = "eng", audioLang = "", server, usenet; }; // usenet: nntp(s)://user:pass@host:port/connections
// Writes files on its own thread: the SD card can take long enough to make the video skip.
class Saver {
public:
    void start(); void stop(); // stop finishes what is waiting
    void put(const std::string &name, std::string text); // empty text removes the file
private:
    std::thread thread; std::mutex m; std::condition_variable cv; std::deque<std::pair<std::string, std::string>> todo; std::map<std::string, size_t> last; bool quit = false;
};
// Remembers where a slow frame during playback spent its time, and writes it to the log once the video is closed.
class FrameLog {
public:
    void mark(int stage); void next(const Player &p); void report();
private:
    struct Slow { double pos; float ms[5]; }; std::vector<Slow> slow; std::vector<double> drops; float ms[5] = {}; uint64_t at = 0; int64_t seen = 0; unsigned frames = 0, slowCount = 0;
};
struct Store {
    Saver saver; void saveProgress(const LibraryItem &); // only this title, small enough to do during a video
    Settings set; Account account; std::vector<Addon> addons; std::vector<LibraryItem> library;
    void load(); void save(); void saveNetwork(); LibraryItem *find(const std::string &id);
};
struct Screen {
    std::shared_ptr<int> life = std::make_shared<int>(0);
    virtual ~Screen() = default;
    virtual void input(In &) = 0; virtual void draw() = 0; virtual bool overlay() const { return false; } virtual bool video() const { return false; } virtual void shown() {}
    virtual std::vector<std::pair<std::string, std::string>> hints() { return {}; }
};
using ScreenP = std::shared_ptr<Screen>;
class App {
public:
    Jobs jobs; Images images; Store store; Player player; FrameLog frames; float time = 0, dt = 0; int addonRevision = 0, libraryRevision = 0;
    bool init(std::string &err); void shutdown(); void frame(In &, int fbW, int fbH);
    void push(ScreenP s) { pending.push_back(std::move(s)); } void pop() { popping = true; }
    void toast(const std::string &s) { note = s; noteUntil = time + 4.5f; }
    void hot(Rect r, std::function<void()> f) { if (hotOn) hots.push_back({r, std::move(f)}); }
    void leaveToRail() { if (stack.empty()) rail = true; }
    bool railFocused() const { return rail; }
    void openDetail(const Meta &); void openStreams(const Meta &, const std::string &videoId, const std::string &videoTitle);
    void play(const Stream &, const Meta &, const std::string &videoId, const std::string &videoTitle);
    void installAddon(const Addon &); void removeAddon(const std::string &url); void moveAddon(const std::string &url, int by);
    void syncDown(bool quiet); void signedIn(); void signOut(); void saveLibraryItem(LibraryItem, bool push);
    void rebuildTabs(); void firstAddons(); bool fetchingFirst = false;
    float syncAt = 1e9f; int syncTries = 0, edits = 0, editing = 0; bool syncLoud = false; std::shared_ptr<std::mutex> accountGate = std::make_shared<std::mutex>();
private:
    void editAddons(std::function<void(std::vector<Addon> &)> edit);
    void drawRail(); void drawHints(Screen &);
    std::vector<ScreenP> tabs, stack, pending; int tab = 0, railSel = 0; bool rail = false, popping = false, hotOn = true; std::string note; float noteUntil = 0;
    struct Hot { Rect r; std::function<void()> f; }; std::vector<Hot> hots; std::shared_ptr<int> life = std::make_shared<int>(0);
};
extern App app;
struct Option { std::string label, detail; std::function<void()> act; bool on = false; };
ScreenP makePicker(const std::string &title, std::vector<Option> options, int selected = 0);
ScreenP makeHome(); ScreenP makeDiscover(); ScreenP makeLibrary(); ScreenP makeSearch(); ScreenP makeAddons(); ScreenP makeSettings();
ScreenP makeDetail(const Meta &); ScreenP makeStreams(const Meta &, const std::string &videoId, const std::string &videoTitle);
ScreenP makePlayer(const Stream &, const std::string &url, const Meta &, const std::string &videoId, const std::string &videoTitle);
std::string clockText(double sec); std::string sizeText(double bytes); std::string typeName(const std::string &);
void spinner(float x, float y, float r);
