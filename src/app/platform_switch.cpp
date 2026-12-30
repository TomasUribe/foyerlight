#ifdef __SWITCH__
#include "gfx.hpp"
#include "platform.hpp"
#include <cstdio>
#include <switch.h>
#include <sys/stat.h>
#ifdef FOYERLIGHT_TEST
#include "script.hpp"
#include <fstream>
#include <iterator>
#endif
// FFmpeg asks for SOCK_CLOEXEC. There is no exec here, and emulators reject the flag (linked with --wrap=socket).
extern "C" { int __real_socket(int, int, int); int __wrap_socket(int d, int t, int p) { return __real_socket(d, t & ~0x10000000, p); } }
namespace platform {
static PadState pad; static u64 repeatAt[4]; static bool touching; static float sx, sy, lx, ly; static FILE *logFile;
bool init(std::string &err) {
    mkdir("sdmc:/config", 0777);
    struct stat st; if (stat("sdmc:/config/foyerlight", &st) && !stat("sdmc:/config/marquee", &st)) rename("sdmc:/config/marquee", "sdmc:/config/foyerlight"); // the name before 0.2.1
    mkdir("sdmc:/config/foyerlight", 0777);
    logFile = freopen("sdmc:/config/foyerlight/log.txt", "w", stderr); if (logFile) setvbuf(stderr, nullptr, _IOLBF, 1024);
    freopen("sdmc:/config/foyerlight/mpv.txt", "w", stdout); setvbuf(stdout, nullptr, _IOLBF, 1024);
    u32 hv = hosversionGet(); fprintf(stderr, "Foyerlight on firmware %u.%u.%u, %s mode\n", HOSVER_MAJOR(hv), HOSVER_MINOR(hv), HOSVER_MICRO(hv), limitedMemory() ? "applet" : "application");
    for (u32 n : {4u, 3u}) { Result r = sslInitialize(n); fprintf(stderr, "TLS with %u sessions: 0x%x\n", n, r); if (R_SUCCEEDED(r)) break; } // mpv's https streams use it without starting it; more sessions let several secure connections open at once
    romfsInit(); plInitialize(PlServiceType_User);
    SocketInitConfig c = *socketGetDefaultInitConfig(); Result rc = 1;
    c.tcp_tx_buf_size = 0x8000; c.tcp_rx_buf_size = 0x10000; c.tcp_tx_buf_max_size = 0x20000; c.sb_efficiency = 8;
    u32 small = c.udp_rx_buf_size; // uTP video data shares one UDP socket, so ask for more room first
    for (u32 n : {9u, 8u, 7u, 4u, 3u}) { bool wide = n == 9; if (wide && limitedMemory()) continue; if (wide) n = 8; c.tcp_rx_buf_max_size = wide ? 0x100000 : 0x40000; // how much may be on its way on one connection: this caps the speed of distant servers
        c.udp_rx_buf_size = n == 8 ? 0x20000 : small; c.num_bsd_sessions = n == 7 ? 8 : n; rc = socketInitialize(&c); fprintf(stderr, "sockets with %u sessions, %u KB for UDP, up to %u KB per connection: 0x%x\n", c.num_bsd_sessions, c.udp_rx_buf_size >> 10, c.tcp_rx_buf_max_size >> 10, rc); if (R_SUCCEEDED(rc)) break; }
    if (R_FAILED(rc)) rc = socketInitializeDefault();
    if (R_FAILED(rc)) { err = "Networking could not start"; return false; }
    padConfigureInput(1, HidNpadStyleSet_NpadStandard); padInitializeDefault(&pad); hidInitializeTouchScreen();
#ifdef FOYERLIGHT_TEST
    { std::ifstream f("sdmc:/config/foyerlight/script.txt"); script::load(std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>())); }
#endif
    return true;
}
void shutdown() { keepAwake(false); socketExit(); sslExit(); plExit(); romfsExit(); }
static bool alive = true;
static void capLogs() { // both logs restart with every launch; a very long session must not grow them without end either
    static unsigned n = 0; if (++n % 600) return;
    if (logFile && ftell(stderr) > 1 << 20) { freopen("sdmc:/config/foyerlight/log.txt", "w", stderr); setvbuf(stderr, nullptr, _IOLBF, 1024); }
    if (ftell(stdout) > 1 << 20) { freopen("sdmc:/config/foyerlight/mpv.txt", "w", stdout); setvbuf(stdout, nullptr, _IOLBF, 1024); }
}
bool running() { capLogs(); return appletMainLoop() && alive; }
bool limitedMemory() { AppletType t = appletGetAppletType(); return t != AppletType_Application && t != AppletType_SystemApplication; }
void poll(In &i) {
#ifdef FOYERLIGHT_TEST
    alive = script::step(i);
    if (i.any()) return;
#endif
    padUpdate(&pad); u64 d = padGetButtonsDown(&pad), h = padGetButtons(&pad), now = armTicksToNs(armGetSystemTick()) / 1000000;
    i.a = d & HidNpadButton_A; i.b = d & HidNpadButton_B; i.x = d & HidNpadButton_X; i.y = d & HidNpadButton_Y; i.l = d & HidNpadButton_L; i.r = d & HidNpadButton_R; i.zl = d & HidNpadButton_ZL; i.zr = d & HidNpadButton_ZR; i.plus = d & HidNpadButton_Plus; i.minus = d & HidNpadButton_Minus;
    const u64 mask[4] = {HidNpadButton_AnyUp, HidNpadButton_AnyDown, HidNpadButton_AnyLeft, HidNpadButton_AnyRight}; bool *out[4] = {&i.up, &i.down, &i.left, &i.right};
    for (int k = 0; k < 4; k++) { if (d & mask[k]) { *out[k] = true; repeatAt[k] = now + 380; } else if ((h & mask[k]) && now >= repeatAt[k]) { *out[k] = true; repeatAt[k] = now + 90; } }
    HidTouchScreenState t = {}; if (!hidGetTouchScreenStates(&t, 1)) return;
    if (t.count) { float x = float(t.touches[0].x) * 1.5f, y = float(t.touches[0].y) * 1.5f; if (!touching) { sx = lx = x; sy = ly = y; touching = true; }
        if (y - ly > 130) { i.up = true; ly = y; } else if (ly - y > 130) { i.down = true; ly = y; } if (x - lx > 130) { i.left = true; lx = x; } else if (lx - x > 130) { i.right = true; lx = x; }
    } else if (touching) { touching = false; if (lx == sx && ly == sy) { i.tap = true; i.tx = sx; i.ty = sy; } }
}
std::string dataDir() { return "sdmc:/config/foyerlight/"; }
std::string assetDir() { return "romfs:/"; }
void loadFonts() { for (auto t : {PlSharedFontType_Standard, PlSharedFontType_ChineseSimplified, PlSharedFontType_ExtChineseSimplified, PlSharedFontType_ChineseTraditional, PlSharedFontType_KO}) { PlFontData f; if (R_SUCCEEDED(plGetSharedFontByType(&f, t))) gfx::addFont(f.address, f.size); } }
bool keyboard(const std::string &title, const std::string &initial, bool pw, std::string &out) {
#ifdef FOYERLIGHT_TEST
    if (script::text(out)) return true;
#endif
    SwkbdConfig k; char buf[1024] = ""; if (R_FAILED(swkbdCreate(&k, 0))) return false;
    if (pw) swkbdConfigMakePresetPassword(&k); else swkbdConfigMakePresetDefault(&k);
    swkbdConfigSetHeaderText(&k, title.c_str()); swkbdConfigSetInitialText(&k, initial.c_str()); swkbdConfigSetStringLenMax(&k, 1000);
    Result r = swkbdShow(&k, buf, sizeof buf); swkbdClose(&k); if (R_FAILED(r)) return false; out = buf; return true;
}
bool openWeb(const std::string &url, std::string &err) {
    if (limitedMemory()) { err = "The browser needs full-memory mode. Open Foyerlight by holding R while starting a game."; return false; }
    WebCommonConfig c; Result r = webPageCreate(&c, url.c_str()); if (R_SUCCEEDED(r)) r = webConfigSetWhitelist(&c, "^http.*"); if (R_SUCCEEDED(r)) r = webConfigShow(&c, nullptr);
    fprintf(stderr, "web applet: 0x%x\n", r); if (R_FAILED(r)) { err = "The console's browser could not open this page"; return false; } return true;
}
void keepAwake(bool on) { appletSetMediaPlaybackState(on); }
std::string scriptedShot() {
#ifdef FOYERLIGHT_TEST
    std::string s = script::shot(); return s.empty() ? s : dataDir() + s;
#else
    return "";
#endif
}
}
#endif
