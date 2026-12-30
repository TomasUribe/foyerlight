#ifndef __SWITCH__
#include "gfx.hpp"
#include "platform.hpp"
#include "script.hpp"
#include <SDL.h>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
namespace platform {
static bool alive = true;
bool init(std::string &) { if (auto *s = getenv("FOYERLIGHT_SCRIPT")) script::load(s); return true; }
void shutdown() {}
bool running() { return alive; }
bool limitedMemory() { return false; }
void poll(In &i) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) alive = false;
        if (e.type == SDL_MOUSEBUTTONUP) { i.tap = true; i.tx = float(e.button.x) * 1.5f; i.ty = float(e.button.y) * 1.5f; }
        if (e.type == SDL_KEYDOWN) switch (e.key.keysym.sym) { case SDLK_RETURN: i.a = true; break; case SDLK_ESCAPE: i.b = true; break; case SDLK_x: i.x = true; break; case SDLK_y: i.y = true; break; case SDLK_q: i.l = true; break; case SDLK_e: i.r = true; break; case SDLK_1: i.zl = true; break; case SDLK_2: i.zr = true; break; case SDLK_p: i.plus = true; break; case SDLK_m: i.minus = true; break; case SDLK_UP: i.up = true; break; case SDLK_DOWN: i.down = true; break; case SDLK_LEFT: i.left = true; break; case SDLK_RIGHT: i.right = true; break; default: break; }
    }
    if (!script::step(i)) alive = false;
}
std::string dataDir() { auto *d = getenv("FOYERLIGHT_DATA"); return d ? d : "build/host/data/"; }
std::string assetDir() { return "romfs/"; }
void loadFonts() {
    static std::vector<std::string> keep; for (auto p : {"romfs/fonts/DejaVuSans.ttf", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"}) { std::ifstream f(p, std::ios::binary); keep.emplace_back(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()); }
    for (auto &k : keep) gfx::addFont(k.data(), k.size());
}
bool keyboard(const std::string &, const std::string &, bool, std::string &out) { return script::text(out); }
bool openWeb(const std::string &u, std::string &err) { err = "On the console this opens the browser: " + u; return false; }
void keepAwake(bool) {}
std::string scriptedShot() { return script::shot(); }
}
#endif
