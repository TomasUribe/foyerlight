// Test driver: "wait 3; down; a; type hello; shot home.ppm; quit". Used by the PC preview and by TEST=1 Switch builds.
#pragma once
#include "platform.hpp"
#include <SDL.h>
#include <cstdlib>
#include <sstream>
#include <vector>
namespace script {
inline std::vector<std::string> cmds; inline size_t at; inline Uint32 till; inline std::string shotName; inline std::vector<std::string> typed;
inline void load(const std::string &s) { std::stringstream ss(s); std::string t; while (std::getline(ss, t, ';')) { t.erase(0, t.find_first_not_of(" \n\r")); while (!t.empty() && isspace((unsigned char)t.back())) t.pop_back(); if (!t.empty()) cmds.push_back(t); } }
inline void press(In &i, const std::string &k) {
    struct { const char *n; bool *v; } m[] = {{"a", &i.a}, {"b", &i.b}, {"x", &i.x}, {"y", &i.y}, {"l", &i.l}, {"r", &i.r}, {"zl", &i.zl}, {"zr", &i.zr}, {"plus", &i.plus}, {"minus", &i.minus}, {"up", &i.up}, {"down", &i.down}, {"left", &i.left}, {"right", &i.right}};
    for (auto &e : m) if (k == e.n) *e.v = true;
}
inline bool step(In &i) { // false after "quit"
    if (at >= cmds.size() || SDL_GetTicks() < till) return true;
    std::string c = cmds[at++]; till = SDL_GetTicks() + 60;
    if (c.rfind("wait ", 0) == 0) till = SDL_GetTicks() + Uint32(atof(c.c_str() + 5) * 1000);
    else if (c.rfind("shot ", 0) == 0) shotName = c.substr(5);
    else if (c.rfind("type ", 0) == 0) typed.push_back(c.substr(5));
    else if (c.rfind("tap ", 0) == 0) i.tap = sscanf(c.c_str(), "tap %f %f", &i.tx, &i.ty) == 2;
    else if (c == "quit") return false;
    else press(i, c);
    return true;
}
inline bool text(std::string &out) { if (typed.empty()) return false; out = typed.front(); typed.erase(typed.begin()); return true; }
inline std::string shot() { std::string s; s.swap(shotName); return s; }
}
