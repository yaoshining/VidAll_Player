#include "mpv_smb_stream.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <mpv/client.h>
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>

namespace vidall::smb {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto kOpenTimeout = 8s;
constexpr auto kReadTimeout = 8s;
constexpr auto kCloseTimeout = 150ms;
constexpr auto kPollInterval = 25ms;
constexpr std::size_t kReadAhead = 512 * 1024;
constexpr std::string_view kPrefix = "vidallsmb://";

bool HasControl(std::string_view str)
{
    return std::any_of(str.begin(), str.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

int Hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool Decode(std::string_view src, std::string& out)
{
    out.clear();
    out.reserve(src.size());
    for (std::size_t i = 0; i < src.size(); ++i) {
        if (src[i] != '%') {
            out.push_back(src[i]);
            continue;
        }
        if (src.size() - i < 3) return false;
        int hi = Hex(src[i + 1]), lo = Hex(src[i + 2]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
    }
    return !HasControl(out);
}

struct Source {
    std::string host, port, share, path, user, password, domain;
};

bool ParseAuthority(std::string_view authority, Source& source)
{
    const auto at = authority.find('@');
    if (at != authority.npos) {
        const auto credentials = authority.substr(0, at);
        const auto colon = credentials.find(':');
        if (!Decode(credentials.substr(0, colon), source.user) ||
            (colon != credentials.npos && !Decode(credentials.substr(colon + 1), source.password))) return false;
        authority.remove_prefix(at + 1);
    }
    if (authority.empty()) return false;
    const bool ipv6 = authority.front() == '[';
    const auto hostEnd = ipv6 ? authority.find(']') : authority.find(':');
    if (ipv6 && hostEnd == authority.npos) return false;
    const auto host = ipv6 ? authority.substr(1, hostEnd - 1) : authority.substr(0, hostEnd);
    if (host.empty()) return false;
    source.host.assign(host);
    if (ipv6) {
        in6_addr addr{};
        if (inet_pton(AF_INET6, source.host.c_str(), &addr) != 1) return false;
    } else if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._") != host.npos) {
        return false;
    }
    const auto delimit = ipv6 ? hostEnd + 1 : hostEnd;
    source.port = "445";
    if (delimit == authority.npos || delimit == authority.size()) return true;
    if (authority[delimit] != ':') return false;
    const auto port = authority.substr(delimit + 1);
    if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != port.npos) return false;
    unsigned number = 0;
    for (char c : port) number = number * 10 + (c - '0');
    if (!number || number > 65535) return false;
    source.port = std::to_string(number);
    return true;
}

bool Parse(std::string_view uri, std::string_view user, std::string_view password, Source& source)
{
    if (!IsSmbUri(uri) || uri.size() > 16384 || HasControl(uri) || HasControl(user) || HasControl(password) ||
        uri.find_first_of("?#") != uri.npos) return false;
    uri.remove_prefix(6);
    const auto slash = uri.find('/');
    if (slash == uri.npos || !ParseAuthority(uri.substr(0, slash), source)) return false;
    if (!user.empty() || !password.empty()) {
        source.user.assign(user);
        source.password.assign(password);
    }
    const auto domainEnd = source.user.find_first_of("\\;");
    if (domainEnd != std::string::npos && domainEnd > 0 && domainEnd + 1 < source.user.size()) {
        source.domain = source.user.substr(0, domainEnd);
        source.user.erase(0, domainEnd + 1);
    }
    uri.remove_prefix(slash + 1);
    std::string part;
    bool share = true;
    for (;;) {
        const auto next = uri.find('/');
        if (!Decode(uri.substr(0, next), part) || part.empty() || part == "." || part == ".." ||
            part.find_first_of("/\\") != part.npos) return false;
        if (share) {
            source.share = part;
            share = false;
        } else {
            if (!source.path.empty()) source.path += '/';
            source.path += part;
        }
        if (next == uri.npos) break;
        uri.remove_prefix(next + 1);
    }
    return !source.path.empty();
}

std::string Endpoint(const std::string& address, const std::string& port)
{
    return (address.find(':') == address.npos ? address : "[" + address + "]") + ":" + port;
}

struct Resolution {
    std::mutex mutex;
    std::condition_variable changed;
    bool done = false;
    std::vector<std::string> endpoints;
};

// libc 的同步 DNS 不可由 mpv 取消。仅 DNS 放到有界工作线程；断网时旧 worker
// 不引用流、会话、密码、文件或 socket，旧 open 可立即返回。
std::atomic<unsigned> resolving{0};
void ResolveHost(std::shared_ptr<Resolution> result, const std::string& host, const std::string& port) noexcept
{
    std::vector<std::string> endpoints;
    try {
        addrinfo hints{};
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_NUMERICSERV;
        addrinfo* list = nullptr;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &list) == 0) {
            std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> answers(list, freeaddrinfo);
            for (auto* addr = list; addr && endpoints.size() < 8; addr = addr->ai_next) {
                char numeric[NI_MAXHOST];
                if (getnameinfo(addr->ai_addr, addr->ai_addrlen, numeric, sizeof(numeric), nullptr, 0,
                                NI_NUMERICHOST) != 0) continue;
                auto endpoint = Endpoint(numeric, port);
                if (std::find(endpoints.begin(), endpoints.end(), endpoint) == endpoints.end()) {
                    endpoints.push_back(std::move(endpoint));
                }
            }
        }
    } catch (...) {
        endpoints.clear();
    }
    {
        std::lock_guard<std::mutex> lock(result->mutex);
        result->endpoints = std::move(endpoints);
        result->done = true;
    }
    --resolving;
    result->changed.notify_one();
}

std::vector<std::string> Resolve(const Source& source, Clock::time_point until, const std::atomic<bool>& revoked)
{
    in_addr ipv4{};
    if (source.host.find(':') != source.host.npos || inet_pton(AF_INET, source.host.c_str(), &ipv4) == 1) {
        return {Endpoint(source.host, source.port)};
    }
    auto result = std::make_shared<Resolution>();
    if (resolving.fetch_add(1) >= 4) {
        --resolving;
        return {};
    }
    try {
        std::thread(ResolveHost, result, source.host, source.port).detach();
    } catch (...) {
        --resolving;
        return {};
    }
    std::unique_lock<std::mutex> lock(result->mutex);
    while (!result->done && !revoked && Clock::now() < until) {
        result->changed.wait_until(lock, std::min(Clock::now() + kPollInterval, until));
    }
    return std::move(result->endpoints);
}

// 上游 context 注册表不是线程安全的。仅串行非阻塞的库调用，不持锁 poll，
// 也不共享 context/file。私有 ELF 的符号不与宿主的 libsmb2 互相绑定。
std::mutex libraryMutex;
template<class Action> auto WithLibrary(Action&& action)
{
    std::lock_guard<std::mutex> lock(libraryMutex);
    return action();
}
} // namespace

struct LoadTicket {
    std::string opaqueUri;
    Source source;
    std::atomic<bool> revoked{false};
};

namespace {
class Stream {
public:
    explicit Stream(std::shared_ptr<LoadTicket> ticket) : ticket_(std::move(ticket)) {}
    ~Stream() { Destroy(); }

    bool Connect()
    {
        const auto until = Clock::now() + kOpenTimeout;
        const auto& source = ticket_->source;
        const auto endpoints = Resolve(source, until, ticket_->revoked);
        for (std::size_t i = 0; i < endpoints.size(); ++i) {
            if (Cancelled() || Clock::now() >= until) return false;
            const auto connectUntil = i + 1 < endpoints.size() ? std::min(Clock::now() + 1500ms, until) : until;
            const auto submitted = WithLibrary([&] {
                ctx_ = smb2_init_context();
                if (!ctx_) return -1;
                smb2_set_authentication(ctx_, SMB2_SEC_NTLMSSP);
                smb2_set_security_mode(ctx_, SMB2_NEGOTIATE_SIGNING_ENABLED);
                smb2_set_user(ctx_, source.user.c_str());
                smb2_set_password(ctx_, source.password.c_str());
                if (!source.domain.empty()) smb2_set_domain(ctx_, source.domain.c_str());
                return smb2_connect_share_async(ctx_, endpoints[i].c_str(), source.share.c_str(),
                                                nullptr, Complete, this);
            });
            if (submitted == 0 && Wait(connectUntil) && status_ == 0) return OpenFile(until);
            Destroy();
        }
        return false;
    }

    static int64_t Read(void* cookie, char* dest, uint64_t count) noexcept
    {
        auto& stream = *static_cast<Stream*>(cookie);
        try { return stream.ReadBytes(dest, count); }
        catch (...) { stream.Destroy(); return -1; }
    }

    static int64_t Seek(void* cookie, int64_t offset) noexcept
    {
        auto& stream = *static_cast<Stream*>(cookie);
        if (offset < 0 || stream.Cancelled() || !stream.ctx_) return MPV_ERROR_GENERIC;
        stream.offset_ = static_cast<uint64_t>(offset);
        return offset;
    }

    static int64_t Size(void* cookie) noexcept { return static_cast<Stream*>(cookie)->size_; }
    static void Cancel(void* cookie) noexcept { static_cast<Stream*>(cookie)->cancelled_ = true; }
    static void Close(void* cookie) noexcept
    {
        std::unique_ptr<Stream> stream(static_cast<Stream*>(cookie));
        try { stream->CloseFile(); } catch (...) { /* 析构仍会释放连接。 */ }
    }

private:
    bool Cancelled() const { return cancelled_ || ticket_->revoked; }

    static void Complete(smb2_context*, int status, void* data, void* opaque) noexcept
    {
        auto& self = *static_cast<Stream*>(opaque);
        self.done_ = true;
        self.status_ = status;
        self.response_ = data;
    }

    // 同一流所有库回调由当前 I/O 线程服务，也可能在 destroy 中同步回调。
    // this、stat_、cache_ 直到 destroy 返回才销毁，不借用 mpv 的 read 缓冲。
    void Destroy() noexcept
    {
        if (ctx_) WithLibrary([&] { smb2_destroy_context(ctx_); });
        ctx_ = nullptr;
        file_ = nullptr;
        done_ = false;
        response_ = nullptr;
    }

    bool Wait(Clock::time_point until)
    {
        while (!Cancelled() && !done_) {
            const auto now = Clock::now();
            if (now >= until) return false;
            std::array<pollfd, 8> fds{};
            std::size_t count = 0;
            WithLibrary([&] {
                int timeout;
                const auto* sockets = smb2_get_fds(ctx_, &count, &timeout);
                count = std::min(count, fds.size());
                const auto events = static_cast<short>(smb2_which_events(ctx_));
                for (std::size_t i = 0; i < count; ++i) fds[i] = {sockets[i], events, 0};
            });
            // 每次只传给 libsmb2 一个已解析端点，因此不需要其多地址定时切换。
            if (!count) return false;
            const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(std::min(until - now,
                std::chrono::duration_cast<Clock::duration>(kPollInterval)));
            const int ready = poll(fds.data(), count, std::max(static_cast<int>(wait.count()), 1));
            if (Cancelled()) return false;
            if (ready < 0 && errno != EINTR) return false;
            if (ready <= 0) continue;
            for (std::size_t i = 0; i < count; ++i) {
                if (!fds[i].revents) continue;
                if (WithLibrary([&] { return smb2_service_fd(ctx_, fds[i].fd, fds[i].revents); }) < 0) return false;
                break;
            }
        }
        return !Cancelled() && done_;
    }

    template<class Submit> bool Run(Clock::time_point until, Submit&& submit)
    {
        if (Cancelled() || Clock::now() >= until) return false;
        done_ = false;
        response_ = nullptr;
        return WithLibrary(submit) == 0 && Wait(until) && status_ >= 0;
    }

    bool OpenFile(Clock::time_point until)
    {
        if (!Run(until, [&] { return smb2_open_async(ctx_, ticket_->source.path.c_str(), O_RDONLY, Complete, this); })) {
            return false;
        }
        file_ = static_cast<smb2fh*>(response_);
        if (!file_ || !Run(until, [&] { return smb2_fstat_async(ctx_, file_, &stat_, Complete, this); }) ||
            stat_.smb2_type != SMB2_TYPE_FILE || stat_.smb2_size > uint64_t(std::numeric_limits<int64_t>::max())) {
            return false;
        }
        size_ = static_cast<int64_t>(stat_.smb2_size);
        const auto maxRead = WithLibrary([&] { return smb2_get_max_read_size(ctx_); });
        cache_.resize(std::min<std::size_t>(kReadAhead, maxRead));
        return !cache_.empty() && !Cancelled();
    }

    int64_t ReadBytes(char* dest, uint64_t count)
    {
        if (Cancelled() || !ctx_) return -1;
        if (!count || offset_ >= uint64_t(size_)) return 0;
        if (offset_ < cacheStart_ || offset_ - cacheStart_ >= cacheLength_) {
            const auto chunk = static_cast<uint32_t>(std::min<uint64_t>(uint64_t(size_) - offset_, cache_.size()));
            if (!Run(Clock::now() + kReadTimeout, [&] {
                return smb2_pread_async(ctx_, file_, cache_.data(), chunk, offset_, Complete, this);
            }) || uint32_t(status_) > chunk) {
                Destroy();
                return -1;
            }
            cacheStart_ = offset_;
            cacheLength_ = static_cast<uint32_t>(status_);
            if (!cacheLength_) return 0;
        }
        const auto index = offset_ - cacheStart_;
        const auto copied = std::min<uint64_t>(count, cacheLength_ - index);
        std::memcpy(dest, cache_.data() + index, copied);
        offset_ += copied;
        return static_cast<int64_t>(copied);
    }

    void CloseFile()
    {
        if (ctx_ && file_ && !Cancelled()) {
            Run(Clock::now() + kCloseTimeout, [&] { return smb2_close_async(ctx_, file_, Complete, this); });
        }
    }

    std::shared_ptr<LoadTicket> ticket_;
    std::atomic<bool> cancelled_{false};
    smb2_context* ctx_ = nullptr;
    smb2fh* file_ = nullptr;
    smb2_stat_64 stat_{};
    bool done_ = false;
    int status_ = -1;
    void* response_ = nullptr;
    int64_t size_ = 0;
    uint64_t offset_ = 0, cacheStart_ = 0, cacheLength_ = 0;
    std::vector<uint8_t> cache_;
};
} // namespace

bool IsSmbUri(std::string_view uri)
{
    return uri.size() >= 6 && (uri[0] == 's' || uri[0] == 'S') &&
        (uri[1] == 'm' || uri[1] == 'M') && (uri[2] == 'b' || uri[2] == 'B') && uri.substr(3, 3) == "://";
}

std::string Registry::Stage(std::string_view uri, std::string_view user, std::string_view password)
{
    auto ticket = std::make_shared<LoadTicket>();
    if (!Parse(uri, user, password, ticket->source)) return {};
    std::lock_guard<std::mutex> lock(mutex_);
    auto opaque = std::string(kPrefix) + std::to_string(++next_);
    ticket->opaqueUri = opaque;
    if (current_) current_->revoked = true;
    current_ = std::move(ticket);
    return opaque;
}

void Registry::Revoke()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (current_) current_->revoked = true;
    current_.reset();
}

int Registry::Open(void* registry, char* uri, mpv_stream_cb_info* info) noexcept
{
    try {
        auto& self = *static_cast<Registry*>(registry);
        std::shared_ptr<LoadTicket> ticket;
        {
            std::lock_guard<std::mutex> lock(self.mutex_);
            if (!self.current_ || self.current_->opaqueUri != uri) return MPV_ERROR_LOADING_FAILED;
            ticket = self.current_;
        }
        auto stream = std::make_unique<Stream>(std::move(ticket));
        if (!stream->Connect()) return MPV_ERROR_LOADING_FAILED;
        *info = {stream.release(), Stream::Read, Stream::Seek, Stream::Size, Stream::Close, Stream::Cancel};
        return 0;
    } catch (...) {
        return MPV_ERROR_LOADING_FAILED;
    }
}

} // namespace vidall::smb
