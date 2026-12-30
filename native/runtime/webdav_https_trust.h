#pragma once

// 仅由已批准的 WebDAV HTTPS 直接媒体入口调用；不负责自动登记或信任证书。
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace vidall::network {
enum class WebDavDirectFormat { None, Matroska, Mov, MpegTs };
struct WebDavTrustOptions {
    bool enabled = false;
    bool ignoreCertificate = false;
    WebDavDirectFormat format = WebDavDirectFormat::None;
    std::string fileOptions;
};
inline const char* directDemuxerName(WebDavDirectFormat format) {
    switch (format) {
    case WebDavDirectFormat::Matroska: return "matroska";
    case WebDavDirectFormat::Mov: return "mov";
    case WebDavDirectFormat::MpegTs: return "mpegts";
    default: return nullptr;
    }
}

inline bool asciiDigit(char c) { return c >= '0' && c <= '9'; }
inline bool asciiAlpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
inline char asciiLower(char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }
inline bool lowerHex(char c) { return asciiDigit(c) || (c >= 'a' && c <= 'f'); }
inline bool hex(char c) { return lowerHex(asciiLower(c)); }

inline bool decimal(std::string_view s, unsigned max, unsigned& out)
{
    if (s.empty() || s.size() > 5 || (s.size() > 1 && s.front() == '0')) return false;
    out = 0;
    for (char c : s) {
        if (!asciiDigit(c)) return false;
        out = out * 10 + unsigned(c - '0');
        if (out > max) return false;
    }
    return true;
}

inline bool canonicalLanAuthority(std::string_view authority, std::string& result)
{
    // 第一阶段仅 RFC1918 IPv4 字面量；不允许 DNS 重绑定、userinfo、IPv6 或代理地址。
    const auto colon = authority.find(':');
    const auto ip = authority.substr(0, colon);
    unsigned port = 443;
    if (colon != std::string_view::npos &&
        (!decimal(authority.substr(colon + 1), 65535, port) || !port)) return false;
    std::array<unsigned, 4> octets{};
    size_t start = 0;
    for (size_t n = 0; n < octets.size(); ++n) {
        const auto dot = ip.find('.', start);
        if ((n == 3) != (dot == std::string_view::npos)) return false;
        const auto part = ip.substr(start, dot == std::string_view::npos ? dot : dot - start);
        if (!decimal(part, 255, octets[n])) return false;
        if (dot != std::string_view::npos) start = dot + 1;
    }
    if (!(octets[0] == 10 || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
          (octets[0] == 192 && octets[1] == 168))) return false;
    result = std::string(ip) + ":" + std::to_string(port);
    return true;
}

inline WebDavDirectFormat directWebDavHttpsFormat(std::string_view uri, std::string_view origin)
{
    constexpr std::string_view prefix = "https://";
    if (uri.substr(0, prefix.size()) != prefix || origin.substr(0, prefix.size()) != prefix ||
        uri.size() > 8192 || uri.find_first_of("?#\\") != std::string_view::npos) return WebDavDirectFormat::None;
    uri.remove_prefix(prefix.size()); origin.remove_prefix(prefix.size());
    const auto slash = uri.find('/');
    if (slash == std::string_view::npos) return WebDavDirectFormat::None;
    std::string sourceAuthority, uriAuthority;
    if (!canonicalLanAuthority(origin, sourceAuthority) ||
        !canonicalLanAuthority(uri.substr(0, slash), uriAuthority) || sourceAuthority != uriAuthority) return WebDavDirectFormat::None;
    const auto path = uri.substr(slash);
    // Suffix chooses an explicit forced demuxer; never auto-probe an untrusted
    // URL into an adaptive/playlist format. Require a nonempty last filename.
    const auto leaf = path.substr(path.rfind('/') + 1);
    const auto dot = leaf.rfind('.');
    if (dot == std::string_view::npos || dot == 0) return WebDavDirectFormat::None;
    std::string suffix(leaf.substr(dot));
    std::transform(suffix.begin(), suffix.end(), suffix.begin(), asciiLower);
    const auto format = suffix == ".mkv" ? WebDavDirectFormat::Matroska :
        (suffix == ".mp4" || suffix == ".mov") ? WebDavDirectFormat::Mov :
        suffix == ".ts" ? WebDavDirectFormat::MpegTs : WebDavDirectFormat::None;
    if (format == WebDavDirectFormat::None) return format;
    for (size_t i = 0; i < path.size(); ++i) {
        const unsigned char c = path[i];
        if (c <= 32 || c >= 127) return WebDavDirectFormat::None; // 必须由调用方 URI 编码。
        if (c == '%') {
            if (i + 2 >= path.size() || !hex(path[i+1]) || !hex(path[i+2])) return WebDavDirectFormat::None;
            // 拒绝编码控制符、反斜线、斜线和零字节；不允许改变 URI 层级。
            const auto nibble = [](char h) { return asciiDigit(h) ? h - '0' : asciiLower(h) - 'a' + 10; };
            const unsigned decoded = unsigned(nibble(path[i+1])*16+nibble(path[i+2]));
            if (decoded < 32 || decoded == 127 || decoded == '/' || decoded == '\\') return WebDavDirectFormat::None;
            i += 2;
        }
    }
    return format;
}

inline bool validPeerName(std::string_view name)
{
    if (name.empty() || name.size() > 253) return false;
    size_t labels = 0;
    for (size_t i = 0; i < name.size();) {
        const size_t dot = name.find('.', i);
        const auto label = name.substr(i, dot == std::string_view::npos ? dot : dot - i);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for (char c : label) if (!asciiAlpha(c) && !asciiDigit(c) && c != '-') return false;
        ++labels;
        if (dot == std::string_view::npos) break;
        i = dot + 1;
        if (i == name.size()) return false;
    }
    return labels != 0;
}

inline bool validSha256(std::string_view sha)
{
    return sha.size() == 64 && std::all_of(sha.begin(), sha.end(), lowerHex);
}

inline bool validPemPath(std::string_view path, std::string_view sha)
{
    if (!validSha256(sha) || path.size() > 512) return false;
    constexpr std::string_view base = "/data/storage/el2/base/";
    if (path.substr(0, base.size()) != base) return false;
    auto rest = path.substr(base.size());
    if (rest.substr(0, 5) == "haps/") {
        rest.remove_prefix(5);
        const auto slash = rest.find('/');
        if (slash == std::string_view::npos || slash == 0) return false;
        for (char c : rest.substr(0, slash))
            if (!asciiAlpha(c) && !asciiDigit(c) && c != '_' && c != '-') return false;
        rest.remove_prefix(slash + 1);
    }
    return rest == "files/vidall-webdav-trust/" + std::string(sha) + ".pem";
}

inline bool validTrustedHeaders(std::string_view headers)
{
    if (headers.size() > 16384) return false;
    while (!headers.empty()) {
        const auto comma = headers.find(',');
        const auto field = headers.substr(0, comma);
        const auto colon = field.find(':');
        if (colon == std::string_view::npos || colon == 0) return false;
        std::string key(field.substr(0, colon));
        std::transform(key.begin(), key.end(), key.begin(), asciiLower);
        if (key != "accept" && key != "accept-language" && key != "authorization" &&
            key != "cookie" && key != "referer" && key != "user-agent") return false;
        for (unsigned char c : field) if (c < 32 || c == 127) return false;
        if (comma == std::string_view::npos) break;
        headers.remove_prefix(comma + 1);
        if (headers.empty()) return false;
    }
    return true;
}

inline std::string quotedOption(std::string_view value)
{
    // mpv OPT_KEYVALUELIST 的 %字节长%值，保留内层逗号和等号而不变为外层选项。
    return "%" + std::to_string(value.size()) + "%" + std::string(value);
}

inline bool makeWebDavTrustOptions(const std::string& uri, const std::string& origin,
                                  const std::string& pemPath, const std::string& pemSha,
                                  const std::string& derSha, const std::string& peerName, const std::string& headers,
                                  WebDavTrustOptions& out)
{
    out = {};
    if (origin.empty() && pemPath.empty() && pemSha.empty() && derSha.empty() && peerName.empty()) return true;
    const auto format = directWebDavHttpsFormat(uri, origin);
    const char* demuxer = directDemuxerName(format);
    if (!demuxer || !validPemPath(pemPath, pemSha) ||
        !validSha256(derSha) || !validPeerName(peerName) || !validTrustedHeaders(headers)) return false;
    const std::string nested = "verifyhost=" + peerName + ",vidall_peer_cert_sha256=" + derSha +
                               ",max_redirects=0,protocol_whitelist=" +
                               quotedOption("https,tls,tcp") + ",http_proxy=";
    out.enabled = true;
    out.format = format;
    // Override pre-existing arbitrary demuxer options even for Matroska/TS.
    // MOV/MP4 explicit external/absolute dref rejection is defence in depth:
    // access-references=no also blocks all demuxer subordinate I/O.
    const std::string demuxOpts = format == WebDavDirectFormat::Mov ?
        quotedOption("enable_drefs=0,use_absolute_path=0") : "";
    out.fileOptions = "tls-verify=yes,tls-ca-file=" + quotedOption(pemPath) + ",tls-cert-file=,tls-key-file=,cookies=no,cookies-file=,referrer=,http-proxy=" +
        ",stream-lavf-o=" + quotedOption(nested) +
        ",demuxer=lavf,demuxer-lavf-format=" + demuxer +
        ",demuxer-lavf-o=" + demuxOpts + ",access-references=no,load-unsafe-playlists=no" +
        ",ytdl=no,autoload-files=no,sub-auto=no,audio-file-auto=no,cover-art-auto=no" +
        ",external-files=,audio-files=,sub-files=,cover-art-files=";
    return true;
}

// 工程内部唯一的例外生成器；所有选项均为本次 loadfile 的 file-local options。
inline bool makeWebDavIgnoreOptions(const std::string& uri, const std::string& mode,
                                   const std::string& origin, const std::string& headers,
                                   WebDavTrustOptions& out)
{
    out = {};
    if (mode != "ignore_certificate" || !validTrustedHeaders(headers)) return false;
    const auto format = directWebDavHttpsFormat(uri, origin);
    const char* demuxer = directDemuxerName(format);
    std::string authority;
    if (!demuxer || !canonicalLanAuthority(std::string_view(origin).substr(8), authority)) return false;
    const std::string normalized = "https://" + authority;
    const std::string nested = "vidall_https_ignore_origin=" + normalized +
        ",tls_verify=0,max_redirects=0,protocol_whitelist=" +
        quotedOption("https,tls,tcp") + ",http_proxy=";
    const std::string demuxOpts = format == WebDavDirectFormat::Mov ?
        quotedOption("enable_drefs=0,use_absolute_path=0") : "";
    out.enabled = true;
    out.ignoreCertificate = true;
    out.format = format;
    out.fileOptions = "tls-verify=no,tls-ca-file=,tls-cert-file=,tls-key-file=,cookies=no,cookies-file=,referrer=,http-proxy=" +
        std::string(",stream-lavf-o=") + quotedOption(nested) +
        ",demuxer=lavf,demuxer-lavf-format=" + demuxer +
        ",demuxer-lavf-o=" + demuxOpts + ",access-references=no,load-unsafe-playlists=no" +
        ",ytdl=no,autoload-files=no,sub-auto=no,audio-file-auto=no,cover-art-auto=no" +
        ",external-files=,audio-files=,sub-files=,cover-art-files=";
    return true;
}

inline bool safeTrustedPlaybackProperty(std::string_view name)
{
    // 明确允许普通播放控制；不允许通过通用属性改变 TLS、协议、解复用或外部文件策略。
    constexpr std::string_view allowed[] = {
        "mute", "volume", "pause", "speed", "hr-seek", "time-pos", "playback-time",
        "percent-pos", "chapter", "edition", "aid", "sid", "vid", "sub-visibility",
        "keepaspect", "panscan", "sub-delay", "audio-delay", "sub-scale", "sub-pos",
        "video-zoom", "video-pan-x", "video-pan-y", "video-rotate", "brightness",
        "contrast", "saturation", "gamma", "hue"
    };
    return std::find(std::begin(allowed), std::end(allowed), name) != std::end(allowed);
}
} // namespace vidall::network
