// devkitPro's FFmpeg 7.1 is built with TLS but without the "https" name, so mpv refuses every https address.
// FFmpeg's http code already handles https itself; it only has to be listed. This file replaces libavformat's
// protocols.o (it defines the same functions, so the linker never takes that one) and adds https to the list.
#ifdef __SWITCH__
#include <cstddef>
#include <cstring>
extern "C" {
struct AVClass;
struct URLProtocol { // FFmpeg 7.1, libavformat/url.h
    const char *name; void *open[4]; void *read, *write; void *more[8]; const AVClass *cls; int privSize, flags; void *dir[6]; const char *whitelist;
};
static_assert(sizeof(URLProtocol) == 0xc0 && offsetof(URLProtocol, read) == 0x28 && offsetof(URLProtocol, cls) == 0x78 && offsetof(URLProtocol, whitelist) == 0xb8, "FFmpeg's URLProtocol changed");
extern const URLProtocol ff_file_protocol, ff_ftp_protocol, ff_http_protocol, ff_httpproxy_protocol, ff_rtmp_protocol, ff_rtp_protocol, ff_tcp_protocol, ff_tls_protocol, ff_udp_protocol;
void *av_calloc(size_t n, size_t size); int av_match_name(const char *name, const char *names);
static const URLProtocol *const *list() {
    static const URLProtocol https = [] { URLProtocol p = ff_http_protocol; p.name = "https"; return p; }();
    static const URLProtocol *const l[] = {&ff_file_protocol, &ff_ftp_protocol, &ff_http_protocol, &https, &ff_httpproxy_protocol, &ff_rtmp_protocol, &ff_rtp_protocol, &ff_tcp_protocol, &ff_tls_protocol, &ff_udp_protocol, nullptr};
    return l;
}
const AVClass *ff_urlcontext_child_class_iterate(void **it) {
    auto i = reinterpret_cast<size_t>(*it); const AVClass *c = nullptr;
    for (; list()[i]; i++) if (list()[i]->cls) { c = list()[i++]->cls; break; }
    *it = reinterpret_cast<void *>(i); return c;
}
const char *avio_enum_protocols(void **at, int output) {
    for (auto i = reinterpret_cast<size_t>(*at); list()[i]; i++) if (output ? list()[i]->write : list()[i]->read) { *at = reinterpret_cast<void *>(i + 1); return list()[i]->name; }
    *at = nullptr; return nullptr;
}
const AVClass *avio_protocol_get_class(const char *name) { for (auto *p = list(); *p; p++) if (!strcmp((*p)->name, name)) return (*p)->cls; return nullptr; }
const URLProtocol **ffurl_get_protocols(const char *allow, const char *deny) {
    auto **r = static_cast<const URLProtocol **>(av_calloc(16, sizeof(void *))); if (!r) return nullptr; size_t n = 0;
    for (auto *p = list(); *p; p++) if ((!allow || !*allow || av_match_name((*p)->name, allow)) && (!deny || !*deny || !av_match_name((*p)->name, deny))) r[n++] = *p;
    return r;
}
}
#endif
