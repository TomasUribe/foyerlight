#include "gfx.hpp"
#include <GLES3/gl3.h>
#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <jpeglib.h>
#include <map>
#include <png.h>
#include <webp/decode.h>
// ---- images --------------------------------------------------------------
struct JErr { jpeg_error_mgr m; jmp_buf j; };
static bool jpeg(const std::string &b, int mw, int mh, Pixels &o) {
    jpeg_decompress_struct c; JErr e; c.err = jpeg_std_error(&e.m);
    e.m.error_exit = [](j_common_ptr p) { longjmp(reinterpret_cast<JErr *>(p->err)->j, 1); }; e.m.output_message = [](j_common_ptr) {};
    std::vector<uint8_t> *row = new std::vector<uint8_t>;
    if (setjmp(e.j)) { jpeg_destroy_decompress(&c); delete row; return false; }
    jpeg_create_decompress(&c); jpeg_mem_src(&c, reinterpret_cast<const unsigned char *>(b.data()), (unsigned long)b.size());
    jpeg_read_header(&c, TRUE);
    if (c.image_width > 12000 || c.image_height > 12000) longjmp(e.j, 1);
    c.scale_denom = 1; while (c.scale_denom < 8 && int(c.image_width / (c.scale_denom * 2)) >= mw && int(c.image_height / (c.scale_denom * 2)) >= mh) c.scale_denom *= 2;
    c.out_color_space = c.jpeg_color_space == JCS_GRAYSCALE ? JCS_GRAYSCALE : JCS_RGB; jpeg_start_decompress(&c);
    o.w = int(c.output_width); o.h = int(c.output_height); o.rgba.resize(size_t(o.w) * size_t(o.h) * 4); int n = c.output_components; row->resize(size_t(o.w * n));
    while (c.output_scanline < c.output_height) {
        uint8_t *d = &o.rgba[size_t(c.output_scanline) * size_t(o.w) * 4], *r = row->data(); jpeg_read_scanlines(&c, &r, 1);
        for (int x = 0; x < o.w; x++, d += 4, r += n) { d[0] = r[0]; d[1] = r[n > 1 ? 1 : 0]; d[2] = r[n > 1 ? 2 : 0]; d[3] = 255; }
    }
    jpeg_finish_decompress(&c); jpeg_destroy_decompress(&c); delete row; return true;
}
bool decodeImage(const std::string &b, int mw, int mh, Pixels &o) {
    if (b.size() < 16) return false;
    auto *u = reinterpret_cast<const uint8_t *>(b.data()); bool ok = false;
    if (u[0] == 0xFF && u[1] == 0xD8) ok = jpeg(b, mw, mh, o);
    else if (!memcmp(u, "\x89PNG", 4)) {
        png_image im; memset(&im, 0, sizeof im); im.version = PNG_IMAGE_VERSION;
        if (png_image_begin_read_from_memory(&im, u, b.size()) && im.width < 8192 && im.height < 8192) {
            im.format = PNG_FORMAT_RGBA; o.w = int(im.width); o.h = int(im.height); o.rgba.resize(PNG_IMAGE_SIZE(im));
            ok = png_image_finish_read(&im, nullptr, o.rgba.data(), 0, nullptr);
        }
        png_image_free(&im);
    } else if (!memcmp(u, "RIFF", 4) && !memcmp(u + 8, "WEBP", 4)) {
        int w, h; if (WebPGetInfo(u, b.size(), &w, &h) && w < 8192 && h < 8192) { o.w = w; o.h = h; o.rgba.resize(size_t(w) * size_t(h) * 4); ok = WebPDecodeRGBAInto(u, b.size(), o.rgba.data(), o.rgba.size(), w * 4); }
    }
    while (ok && (o.w / 2 >= mw && o.h / 2 >= mh)) { // halve with a box filter until close to the target
        Pixels s; s.w = o.w / 2; s.h = o.h / 2; s.rgba.resize(size_t(s.w) * size_t(s.h) * 4); size_t st = size_t(o.w) * 4;
        for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) for (size_t k = 0; k < 4; k++) { const uint8_t *p = &o.rgba[size_t(y) * 2 * st + size_t(x) * 8 + k]; s.rgba[(size_t(y) * size_t(s.w) + size_t(x)) * 4 + k] = uint8_t((p[0] + p[4] + p[st] + p[st + 4]) / 4); }
        o = std::move(s);
    }
    return ok;
}
namespace gfx {
struct V { float x, y, u, v; float c[4]; float lx, ly, hw, hh, rad, mode; };
static std::vector<V> batch; static unsigned prog, vao, vbo, atlas, curTex; static int fw, fh;
static FT_Library ft; static std::vector<FT_Face> faces;
struct Glyph { float u0, v0, u1, v1; int w, h, l, t; float adv; };
static std::map<uint64_t, Glyph> glyphs; static const int AS = 2048; static int ax = 1, ay = 1, ah = 0;
static const char *VS = R"(#version 300 es
layout(location=0) in vec2 p; layout(location=1) in vec2 uv; layout(location=2) in vec4 c; layout(location=3) in vec4 l; layout(location=4) in vec2 m;
out vec2 vuv; out vec4 vc; out vec4 vl; out vec2 vm;
void main(){ vuv=uv; vc=c; vl=l; vm=m; gl_Position=vec4(p.x/960.0-1.0, 1.0-p.y/540.0, 0.0, 1.0); })";
static const char *FS = R"(#version 300 es
precision highp float; in vec2 vuv; in vec4 vc; in vec4 vl; in vec2 vm; uniform sampler2D t; out vec4 o;
void main(){ vec4 c=vc; if(vm.y>1.5) c.a*=texture(t,vuv).r; else { if(vm.y>0.5) c*=texture(t,vuv);
 vec2 q=abs(vl.xy)-vl.zw+vm.x; float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-vm.x; if(vm.x>0.0) c.a*=clamp(0.5-d,0.0,1.0);} o=vec4(c.rgb*c.a,c.a); })";
static unsigned shader(GLenum t, const char *s) { unsigned h = glCreateShader(t); glShaderSource(h, 1, &s, nullptr); glCompileShader(h); int ok; glGetShaderiv(h, GL_COMPILE_STATUS, &ok); if (!ok) { char b[512]; glGetShaderInfoLog(h, 512, nullptr, b); fprintf(stderr, "shader: %s\n", b); } return h; }
static void resetAtlas() { glyphs.clear(); ax = ay = 1; ah = 0; std::vector<uint8_t> z(size_t(AS) * AS); glBindTexture(GL_TEXTURE_2D, atlas); glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, AS, AS, 0, GL_RED, GL_UNSIGNED_BYTE, z.data()); }
bool init() {
    prog = glCreateProgram(); glAttachShader(prog, shader(GL_VERTEX_SHADER, VS)); glAttachShader(prog, shader(GL_FRAGMENT_SHADER, FS)); glLinkProgram(prog);
    int ok; glGetProgramiv(prog, GL_LINK_STATUS, &ok); if (!ok) return false;
    glGenVertexArrays(1, &vao); glGenBuffers(1, &vbo); glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    const int n[5] = {2, 2, 4, 4, 2}; size_t off = 0;
    for (unsigned i = 0; i < 5; i++) { glEnableVertexAttribArray(i); glVertexAttribPointer(i, n[i], GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(off)); off += size_t(n[i]) * 4; }
    glBindVertexArray(0);
    glGenTextures(1, &atlas); resetAtlas(); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    return FT_Init_FreeType(&ft) == 0;
}
void addFont(const void *d, size_t n) { FT_Face f; if (d && n && !FT_New_Memory_Face(ft, static_cast<const FT_Byte *>(d), FT_Long(n), 0, &f)) faces.push_back(f); }
static void flush() {
    if (batch.empty()) return;
    glBindTexture(GL_TEXTURE_2D, curTex ? curTex : atlas); glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(batch.size() * sizeof(V)), batch.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(batch.size())); batch.clear();
}
void begin(int w, int h, bool clear) { // mpv leaves its own GL state behind, so set everything used here
    fw = w; fh = h; glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST); glColorMask(1, 1, 1, 1);
    if (clear) { glClearColor(0.043f, 0.063f, 0.082f, 1); glClear(GL_COLOR_BUFFER_BIT); }
    glEnable(GL_BLEND); glBlendEquation(GL_FUNC_ADD); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); glActiveTexture(GL_TEXTURE0); glBindSampler(0, 0);
    glUseProgram(prog); glUniform1i(glGetUniformLocation(prog, "t"), 0); glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, vbo); glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); curTex = 0;
}
void end() { flush(); glDisable(GL_SCISSOR_TEST); glBindVertexArray(0); glUseProgram(0); }
static void quad(Rect r, const Color c[4], float u0, float v0, float u1, float v1, float rad, float mode, unsigned tex) {
    if (tex != curTex) { flush(); curTex = tex; }
    float hw = r.w / 2, hh = r.h / 2;
    auto v = [&](int i) { bool R = i & 1, B = i & 2; const Color &k = c[i]; return V{r.x + (R ? r.w : 0), r.y + (B ? r.h : 0), R ? u1 : u0, B ? v1 : v0, {k.r, k.g, k.b, k.a}, R ? hw : -hw, B ? hh : -hh, hw, hh, std::min({rad, hw, hh}), mode}; };
    for (int i : {0, 1, 2, 2, 1, 3}) batch.push_back(v(i));
}
void rect(Rect r, Color c, float rad) { Color k[4] = {c, c, c, c}; quad(r, k, 0, 0, 0, 0, rad, 0, 0); }
void gradient(Rect r, Color a, Color b, Color c, Color d, float rad) { Color k[4] = {a, b, c, d}; quad(r, k, 0, 0, 0, 0, rad, 0, 0); }
void outline(Rect r, Color c, float w, float rad) { // eight pieces would be exact; a stroke of thin rects plus arcs is visually the same
    const int n = 10; float R = std::min({rad, r.w / 2, r.h / 2}), h = w / 2;
    rect({r.x + R, r.y - h, r.w - 2 * R, w}, c); rect({r.x + R, r.y + r.h - h, r.w - 2 * R, w}, c); rect({r.x - h, r.y + R, w, r.h - 2 * R}, c); rect({r.x + r.w - h, r.y + R, w, r.h - 2 * R}, c);
    if (R <= 0) return;
    if (curTex) { flush(); curTex = 0; }
    const float cx[4] = {r.x + r.w - R, r.x + R, r.x + R, r.x + r.w - R}, cy[4] = {r.y + r.h - R, r.y + r.h - R, r.y + R, r.y + R};
    for (int q = 0; q < 4; q++) for (int i = 0; i < n; i++) {
        float a0 = float(M_PI_2) * (float(q) + float(i) / n), a1 = float(M_PI_2) * (float(q) + float(i + 1) / n);
        auto v = [&](float a, float rr) { return V{cx[q] + std::cos(a) * rr, cy[q] + std::sin(a) * rr, 0, 0, {c.r, c.g, c.b, c.a}, 0, 0, 1, 1, 0, 0}; };
        V p[4] = {v(a0, R - h), v(a0, R + h), v(a1, R - h), v(a1, R + h)}; for (int k : {0, 1, 2, 2, 1, 3}) batch.push_back(p[k]);
    }
}
unsigned makeTexture(const Pixels &p) {
    flush(); unsigned t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, p.w, p.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, p.rgba.data()); glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); return t;
}
void freeTexture(unsigned t) { flush(); curTex = 0; glDeleteTextures(1, &t); }
void image(unsigned t, int tw, int th, Rect r, float rad, float al) {
    float s = std::max(r.w / float(tw), r.h / float(th)), u = r.w / (float(tw) * s), v = r.h / (float(th) * s); Color c{1, 1, 1, al}, k[4] = {c, c, c, c};
    quad(r, k, (1 - u) / 2, (1 - v) / 2, (1 + u) / 2, (1 + v) / 2, rad, 1, t);
}
static uint32_t next(const std::string &s, size_t &i) {
    unsigned char c = (unsigned char)s[i++]; if (c < 0x80) return c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0; if (!n) return 0xFFFD;
    uint32_t u = c & (0x3F >> n); while (n-- && i < s.size() && (s[i] & 0xC0) == 0x80) u = u << 6 | (uint32_t(s[i++]) & 63); return u;
}
static const Glyph *glyph(uint32_t cp, float size, bool bold) {
    int px = int(size + 0.5f); uint64_t key = uint64_t(cp) << 16 | uint64_t(px) << 1 | uint64_t(bold); auto it = glyphs.find(key); if (it != glyphs.end()) return &it->second;
    FT_Face f = nullptr; for (auto x : faces) if (FT_Get_Char_Index(x, cp)) { f = x; break; }
    if (!f) { if (cp == '?' || faces.empty() || cp < 32) return nullptr; if (cp == 0xFE0F || cp == 0x200D) return nullptr; return glyph('?', size, bold); }
    FT_Set_Pixel_Sizes(f, 0, FT_UInt(px)); if (FT_Load_Char(f, cp, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT)) return nullptr;
    float extra = 0; if (bold && f->glyph->format == FT_GLYPH_FORMAT_OUTLINE) { FT_Pos e = FT_Pos(size * 64 / 26); FT_Outline_Embolden(&f->glyph->outline, e); extra = float(e) / 64 * 0.7f; }
    FT_Render_Glyph(f->glyph, FT_RENDER_MODE_NORMAL); auto &b = f->glyph->bitmap; int w = int(b.width), h = int(b.rows);
    if (ax + w + 1 >= AS) { ax = 1; ay += ah + 1; ah = 0; }
    if (ay + h + 1 >= AS) { flush(); resetAtlas(); }
    glBindTexture(GL_TEXTURE_2D, atlas); if (w && h) { std::vector<uint8_t> t(size_t(w * h)); for (int y = 0; y < h; y++) memcpy(&t[size_t(y * w)], b.buffer + y * b.pitch, size_t(w)); glTexSubImage2D(GL_TEXTURE_2D, 0, ax, ay, w, h, GL_RED, GL_UNSIGNED_BYTE, t.data()); }
    Glyph g{float(ax) / AS, float(ay) / AS, float(ax + w) / AS, float(ay + h) / AS, w, h, f->glyph->bitmap_left, f->glyph->bitmap_top, float(f->glyph->linearHoriAdvance) / 65536 + extra};
    ax += w + 1; ah = std::max(ah, h); return &(glyphs[key] = g);
}
float measure(const std::string &s, float size, bool bold) { float x = 0; for (size_t i = 0; i < s.size();) if (auto *g = glyph(next(s, i), size, bold)) x += g->adv; return x; }
float text(const std::string &in, float x, float y, float size, Color c, bool bold, Align al, float maxW) {
    std::string s = in; for (auto &ch : s) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    float w = measure(s, size, bold);
    if (maxW > 0 && w > maxW) {
        float dots = measure("…", size, bold), a = 0; size_t i = 0, cut = 0;
        while (i < s.size()) { auto *g = glyph(next(s, i), size, bold); if (g) a += g->adv; if (a + dots > maxW) break; cut = i; }
        while (cut && s[cut - 1] == ' ') cut--;
        s = s.substr(0, cut) + "…"; w = measure(s, size, bold);
    }
    if (al == Center) x -= w / 2; else if (al == Right) x -= w;
    float base = std::round(y + size * 0.95f); Color k[4] = {c, c, c, c};
    for (size_t i = 0; i < s.size();) { auto *p = glyph(next(s, i), size, bold); if (!p) continue; Glyph g = *p; if (g.w) quad({std::round(x + float(g.l)), base - float(g.t), float(g.w), float(g.h)}, k, g.u0, g.v0, g.u1, g.v1, 0, 2, 0); x += g.adv; }
    return w;
}
int paragraph(const std::string &s, float x, float y, float size, Color c, float width, int maxLines, float lh) {
    if (lh <= 0) lh = size * 1.45f;
    int line = 0; size_t p = 0;
    while (p < s.size() && line < maxLines) {
        float w = 0; size_t i = p, brk = p; bool nl = false;
        while (i < s.size()) {
            size_t b = i; uint32_t cp = next(s, i); if (cp == '\n') { brk = b; nl = true; break; }
            auto *g = glyph(cp, size, false); float a = g ? g->adv : 0;
            if (w + a > width) { if (brk == p) brk = b > p ? b : i; break; }
            w += a; if (cp == ' ' || cp > 0x2E80) brk = i; if (i >= s.size()) brk = i;
        }
        bool last = line == maxLines - 1 && brk < s.size();
        text(last ? s.substr(p, brk - p) + "…" : s.substr(p, brk - p), x, y + float(line) * lh, size, c); line++; p = brk + (nl ? 1 : 0); while (p < s.size() && s[p] == ' ') p++;
    }
    return line;
}
void clip(const Rect *r) {
    flush(); if (!r) { glDisable(GL_SCISSOR_TEST); return; }
    float sx = float(fw) / W, sy = float(fh) / H; glEnable(GL_SCISSOR_TEST); glScissor(int(r->x * sx), int((H - r->y - r->h) * sy), int(r->w * sx), int(r->h * sy));
}
bool screenshot(const std::string &path, int w, int h) {
    std::vector<uint8_t> p(size_t(w) * size_t(h) * 4); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, p.data()); FILE *f = fopen(path.c_str(), "wb"); if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h); for (int y = h - 1; y >= 0; y--) for (int x = 0; x < w; x++) fwrite(&p[(size_t(y) * size_t(w) + size_t(x)) * 4], 1, 3, f);
    fclose(f); return true;
}
}
