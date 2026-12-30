#include "app.hpp"
#include <SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
int main(int, char **) {
    std::string err; bool ok = platform::init(err);
    std::set_terminate([] { if (auto e = std::current_exception()) { try { std::rethrow_exception(e); } catch (const std::exception &x) { fprintf(stderr, "fatal: %s\n", x.what()); } catch (...) { fprintf(stderr, "fatal: unknown exception\n"); } } fflush(stderr); fclose(stderr); abort(); });
    if (SDL_Init(SDL_INIT_VIDEO) < 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#ifdef __SWITCH__
    int w = 1920, h = 1080; Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN;
#else
    int w = 1280, h = 720; Uint32 flags = SDL_WINDOW_OPENGL | (getenv("FOYERLIGHT_SCRIPT") ? SDL_WINDOW_HIDDEN : 0);
#endif
    SDL_Window *win = SDL_CreateWindow("Foyerlight", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, flags); SDL_GLContext gl = win ? SDL_GL_CreateContext(win) : nullptr;
    if (!gl) { fprintf(stderr, "OpenGL: %s\n", SDL_GetError()); return 1; }
    SDL_GL_SetSwapInterval(1); SDL_GL_GetDrawableSize(win, &w, &h); fprintf(stderr, "window %dx%d\n", w, h);
    if (!gfx::init()) { fprintf(stderr, "renderer failed\n"); return 1; }
    platform::loadFonts(); if (ok) ok = app.init(err);
    if (!ok) fprintf(stderr, "start failed: %s\n", err.c_str());
    Uint64 last = SDL_GetPerformanceCounter(); bool quit = false;
    while (platform::running() && !quit) {
        Uint64 n = SDL_GetPerformanceCounter(); app.dt = std::min(0.1f, float(double(n - last) / double(SDL_GetPerformanceFrequency()))); app.time += app.dt; last = n;
        In in; platform::poll(in); if (ok) app.frames.mark(4);
        if (ok) { app.frame(in, w, h); if (in.plus && !app.player.active) quit = true; }
        else { gfx::begin(w, h, true); gfx::text("Foyerlight could not start", 960, 460, 44, INK, true, gfx::Center); gfx::text(err, 960, 530, 28, DIM, false, gfx::Center); gfx::text("Press + to exit", 960, 600, 28, DIM, false, gfx::Center); gfx::end(); quit = in.plus; }
        std::string s = platform::scriptedShot(); if (!s.empty()) gfx::screenshot(s, w, h);
        SDL_GL_SwapWindow(win); if (ok) { app.player.swapped(); app.frames.mark(3); app.frames.next(app.player); }
    }
    if (ok) app.shutdown();
    SDL_GL_DeleteContext(gl); SDL_DestroyWindow(win); SDL_Quit(); platform::shutdown(); return 0;
}
