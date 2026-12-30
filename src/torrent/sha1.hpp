#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#ifdef __SWITCH__
extern "C" void sha1CalculateHash(void *dst, const void *src, size_t size); // libnx, uses the CPU's SHA instructions
#endif
namespace bt {
inline std::string sha1(const void *data, size_t len) {
#ifdef __SWITCH__
    std::string fast(20, 0); sha1CalculateHash(&fast[0], data, len); return fast;
#else
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    auto rol = [](uint32_t v, int n) { return v << n | v >> (32 - n); };
    auto block = [&](const uint8_t *p) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 | uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        auto step = [&](uint32_t f, uint32_t k, uint32_t x) { uint32_t t = rol(a, 5) + f + e + k + x; e = d; d = c; c = rol(b, 30); b = a; a = t; };
        int i = 0;
        for (; i < 20; i++) step(d ^ (b & (c ^ d)), 0x5A827999, w[i]);
        for (; i < 40; i++) step(b ^ c ^ d, 0x6ED9EBA1, w[i]);
        for (; i < 60; i++) step((b & c) | (d & (b | c)), 0x8F1BBCDC, w[i]);
        for (; i < 80; i++) step(b ^ c ^ d, 0xCA62C1D6, w[i]);
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    };
    auto *p = static_cast<const uint8_t *>(data); size_t n = len;
    for (; n >= 64; n -= 64, p += 64) block(p);
    uint8_t tail[128] = {}; memcpy(tail, p, n); tail[n] = 0x80;
    size_t tl = n < 56 ? 64 : 128; uint64_t bits = uint64_t(len) * 8;
    for (int i = 0; i < 8; i++) tail[tl - 1 - i] = uint8_t(bits >> (i * 8));
    block(tail); if (tl == 128) block(tail + 64);
    std::string o(20, 0);
    for (int i = 0; i < 20; i++) o[i] = char(h[i / 4] >> (24 - 8 * (i % 4)));
    return o;
#endif
}
}
