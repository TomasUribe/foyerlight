// 2D renderer on OpenGL ES 3: rounded rectangles, images and text on a 1920x1080 canvas.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
struct Rect { float x = 0, y = 0, w = 0, h = 0; bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; } };
struct Color { float r, g, b, a; Color fade(float k) const { return {r, g, b, a * k}; } };
constexpr Color rgb(uint32_t v, float a = 1) { return {float(v >> 16 & 255) / 255, float(v >> 8 & 255) / 255, float(v & 255) / 255, a}; }
struct Pixels { int w = 0, h = 0; std::vector<uint8_t> rgba; };
bool decodeImage(const std::string &bytes, int maxW, int maxH, Pixels &out); // JPEG, PNG or WebP
namespace gfx {
constexpr float W = 1920, H = 1080;
bool init();
void addFont(const void *data, size_t size); // memory must stay valid; first font has priority
void begin(int fbW, int fbH, bool clear);
void end();
void rect(Rect r, Color c, float radius = 0);
void gradient(Rect r, Color tl, Color tr, Color bl, Color br, float radius = 0);
void outline(Rect r, Color c, float width, float radius);
unsigned makeTexture(const Pixels &);
void freeTexture(unsigned);
void image(unsigned tex, int texW, int texH, Rect r, float radius = 0, float alpha = 1); // crops to cover r
enum Align { Left, Center, Right };
float text(const std::string &s, float x, float y, float size, Color c, bool bold = false, Align al = Left, float maxW = 0); // y = top; returns width
float measure(const std::string &s, float size, bool bold = false);
int paragraph(const std::string &s, float x, float y, float size, Color c, float width, int maxLines, float lineH = 0); // returns lines drawn
void clip(const Rect *r); // null removes the clip
bool screenshot(const std::string &ppmPath, int fbW, int fbH);
}
