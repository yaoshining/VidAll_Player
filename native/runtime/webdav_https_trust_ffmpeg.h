#pragma once
#include "webdav_https_trust.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
extern "C" {
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/base64.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/sha.h>
}

namespace vidall::network {
inline bool supportsVerifiedWebDavTls()
{
    // 不以旧 core 或其它 TLS backend 能力猜测。实际受控 FFmpeg9.1 GnuTLS 开关已核验。
    if ((avformat_version() >> 16) != 63) return false;
    const char* config = avformat_configuration();
    if (!config || !std::strstr(config, "--enable-gnutls")) return false;
    const AVClass* https = avio_protocol_get_class("https");
    const AVClass* tls = avio_protocol_get_class("tls");
    if (!https || !tls) return false;
    const auto has = [](const AVClass* cls, const char* name) {
        return av_opt_find(&cls, name, nullptr, 0, AV_OPT_SEARCH_FAKE_OBJ) != nullptr;
    };
    return has(https, "max_redirects") && has(tls, "tls_verify") &&
           has(tls, "ca_file") && has(tls, "verifyhost") && has(tls, "vidall_peer_cert_sha256");
}

inline bool supportsScopedWebDavIgnore()
{
    if (!supportsVerifiedWebDavTls()) return false;
    const AVClass* https = avio_protocol_get_class("https");
    const AVClass* tls = avio_protocol_get_class("tls");
    if (!https || !tls) return false;
    const auto has = [](const AVClass* cls) {
        const AVOption* value = av_opt_find(&cls, "vidall_https_ignore_origin", nullptr, 0, AV_OPT_SEARCH_FAKE_OBJ);
        return value && value->type == AV_OPT_TYPE_STRING;
    };
    // HTTP scope option + direct TLS reject-only marker are both required.
    return has(https) && has(tls);
}

inline bool supportsWebDavDemuxer(WebDavDirectFormat format)
{
    const char* name = directDemuxerName(format);
    const AVInputFormat* input = name ? av_find_input_format(name) : nullptr;
    if (!input || (input->flags & AVFMT_NOFILE)) return false;
    if (format != WebDavDirectFormat::Mov) return true;
    const AVClass* cls = input->priv_class;
    if (!cls) return false;
    const auto supported = [&cls](const char* option) {
        const AVOption* value = av_opt_find(&cls, option, nullptr, 0, AV_OPT_SEARCH_FAKE_OBJ);
        return value && value->type == AV_OPT_TYPE_BOOL;
    };
    return supported("enable_drefs") && supported("use_absolute_path");
}

inline bool exactPemSha256(const std::vector<uint8_t>& bytes, std::string_view want)
{
    if (bytes.empty() || want.size() != 64) return false;
    AVSHA* sha = av_sha_alloc();
    if (!sha) return false;
    if (av_sha_init(sha, 256) < 0) { av_free(sha); return false; }
    av_sha_update(sha, bytes.data(), bytes.size());
    uint8_t digest[32]{};
    av_sha_final(sha, digest); av_free(sha);
    constexpr char hexChars[] = "0123456789abcdef";
    std::string actual; actual.reserve(64);
    for (uint8_t v : digest) {
        actual.push_back(hexChars[v >> 4]);
        actual.push_back(hexChars[v & 15]);
    }
    return actual == want;
}

inline bool singleCertificatePem(std::string_view text)
{
    constexpr std::string_view begin = "-----BEGIN CERTIFICATE-----";
    constexpr std::string_view end = "-----END CERTIFICATE-----";
    const auto suffix = text.find(end);
    if (text.substr(0, begin.size()) != begin || suffix == std::string_view::npos ||
        suffix <= begin.size() || text.find(begin, begin.size()) != std::string_view::npos) return false;
    // 仅允许一个 ASCII PEM certificate；不接受 bundle、private key、附带额外信任材料。
    for (size_t i = begin.size(); i < suffix; ++i) {
        const char ch = text[i];
        if (!asciiAlpha(ch) && !asciiDigit(ch) && ch != '+' && ch != '/' && ch != '=' &&
            ch != '\r' && ch != '\n') return false;
    }
    for (char ch : text.substr(suffix + end.size())) if (ch != '\r' && ch != '\n') return false;
    return true;
}

inline bool matchesApprovedPem(const std::vector<uint8_t>& pem, std::string_view pemHash,
                              std::string_view derHash)
{
    if (pem.empty()) return false;
    const std::string_view text(reinterpret_cast<const char*>(pem.data()), pem.size());
    if (!singleCertificatePem(text) || !exactPemSha256(pem, pemHash) || !validSha256(derHash)) return false;
    constexpr std::string_view begin = "-----BEGIN CERTIFICATE-----", end = "-----END CERTIFICATE-----";
    const auto suffix = text.find(end);
    std::string base64; base64.reserve(suffix - begin.size());
    for (char ch : text.substr(begin.size(), suffix - begin.size()))
        if (ch != '\r' && ch != '\n') base64.push_back(ch);
    if (base64.empty() || base64.size() % 4) return false;
    const auto padding = base64.find('=');
    if (padding != std::string::npos &&
        (base64.size() - padding > 2 || base64.find_first_not_of('=', padding) != std::string::npos)) return false;
    std::vector<uint8_t> der(base64.size());
    const int count = av_base64_decode(der.data(), base64.c_str(), int(der.size()));
    if (count <= 0) return false;
    der.resize(size_t(count));
    // 绑定同一批准的 PEM 原字节与其中的证书 DER；握手仍独立核对实际收到的 leaf DER。
    return exactPemSha256(der, derHash);
}

inline bool verifiedCertificateFile(const std::string& path, const std::string& hash, const std::string& derHash)
{
    if (!validPemPath(path, hash)) return false;
    // 仅 app-owned 内容寻址目录；不跟随符号链接、允许的文件大小有界、禁止其它用户写入。
    char* resolved = realpath(path.c_str(), nullptr);
    const bool pathMatches = resolved && path == resolved;
    std::free(resolved);
    if (!pathMatches) return false;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat st{};
    const bool safe = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
                      !(st.st_mode & (S_IWGRP | S_IWOTH)) && st.st_size > 0 && st.st_size <= 65536;
    if (!safe) { close(fd); return false; }
    std::vector<uint8_t> pem(size_t(st.st_size));
    size_t readBytes = 0;
    while (readBytes < pem.size()) {
        const ssize_t n = read(fd, pem.data() + readBytes, pem.size() - readBytes);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); return false; }
        readBytes += size_t(n);
    }
    uint8_t extra{};
    ssize_t remainder;
    do { remainder = read(fd, &extra, 1); } while (remainder < 0 && errno == EINTR);
    struct stat after{};
    const bool unchanged = remainder == 0 && fstat(fd, &after) == 0 &&
        after.st_size == st.st_size && after.st_dev == st.st_dev && after.st_ino == st.st_ino;
    close(fd);
    return unchanged && matchesApprovedPem(pem, hash, derHash);
}
} // namespace vidall::network
