#include "mpv_smb_stream.h"

#include <poll.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <future>
#include <string>
#include <thread>
#include <vector>
#include <mpv/client.h>
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>

// 假传输只替代 libsmb2；真实 mpv 回调入口、文件游标、poll 和取消路径照常执行。
struct smb2_context {
    int fd[2];
    bool stalled = false;
    smb2_command_cb callback = nullptr;
    void* opaque = nullptr;
    std::string user, password;
};
struct smb2fh {};
static smb2fh file;
static std::atomic<int> live{0}, started{0}, reads{0}, closes{0};
static constexpr int64_t kSize = 2000000;
static void Complete(smb2_context* ctx, int status, void* data, smb2_command_cb cb, void* opaque)
{
    if (!ctx->stalled) { cb(ctx, status, data, opaque); return; }
    ctx->callback = cb;
    ctx->opaque = opaque;
    ++started;
}
extern "C" {
smb2_context* smb2_init_context() {
    auto* ctx = new smb2_context;
    assert(pipe(ctx->fd) == 0);
    ++live;
    return ctx;
}
void smb2_destroy_context(smb2_context* ctx) {
    if (ctx->callback) ctx->callback(ctx, -1, nullptr, ctx->opaque);
    --live;
    close(ctx->fd[0]); close(ctx->fd[1]); delete ctx;
}
void smb2_set_user(smb2_context* ctx, const char* user) { ctx->user = user; }
void smb2_set_password(smb2_context* ctx, const char* pass) { ctx->password = pass; }
void smb2_set_domain(smb2_context*, const char*) {}
void smb2_set_authentication(smb2_context*, int) {}
void smb2_set_security_mode(smb2_context*, uint16_t) {}
void smb2_set_timeout(smb2_context*, int) {}
int smb2_connect_share_async(smb2_context* ctx, const char* server, const char* share,
                             const char*, smb2_command_cb cb, void* opaque) {
    assert(std::string(server) == "127.0.0.1:1445");
    if (std::string(share) == "标题") {
        assert(ctx->user == "header-user" && ctx->password == "header:secret");
    } else if (std::string(share) == "userinfo") {
        assert(ctx->user == "u@x" && ctx->password == "p:x");
    } else {
        assert(ctx->user.empty() && ctx->password.empty());
    }
    ctx->stalled = std::string(share) == "stall-open";
    Complete(ctx, std::string(share) == "denied" ? -13 : 0, nullptr, cb, opaque);
    return 0;
}
int smb2_open_async(smb2_context* ctx, const char* path, int flags, smb2_command_cb cb, void* opaque) {
    assert(flags == 0);
    const std::string name(path);
    assert(name == "file.mkv" || name == "中文/a #?%+.mkv" || name == "stall-read.mkv");
    Complete(ctx, 0, &file, cb, opaque);
    ctx->stalled = name == "stall-read.mkv";
    return 0;
}
int smb2_fstat_async(smb2_context* ctx, smb2fh*, smb2_stat_64* st, smb2_command_cb cb, void* opaque) {
    st->smb2_type = SMB2_TYPE_FILE;
    st->smb2_size = kSize;
    cb(ctx, 0, nullptr, opaque);
    return 0;
}
int smb2_close_async(smb2_context* ctx, smb2fh*, smb2_command_cb cb, void* opaque) {
    ++closes;
    Complete(ctx, 0, nullptr, cb, opaque);
    return 0;
}
uint32_t smb2_get_max_read_size(smb2_context*) { return 1024 * 1024; }
int smb2_pread_async(smb2_context* ctx, smb2fh*, uint8_t* buf, uint32_t size,
                    uint64_t offset, smb2_command_cb cb, void* opaque) {
    ++reads;
    assert(size <= 1024 * 1024 && offset + size <= kSize);
    for (uint32_t i = 0; i < size; ++i) buf[i] = (offset + i) % 127;
    Complete(ctx, size, nullptr, cb, opaque);
    return 0;
}
const t_socket* smb2_get_fds(smb2_context* ctx, size_t* count, int* timeout) {
    *count = 1; *timeout = -1; return ctx->fd;
}
int smb2_which_events(smb2_context*) { return POLLIN; }
int smb2_service_fd(smb2_context*, t_socket, int) { assert(false); return -1; }
}

using vidall::smb::Registry;
using namespace std::chrono_literals;
static std::string Uri(const char* path) { return std::string("smb://127.0.0.1:1445/") + path; }
static mpv_stream_cb_info Open(Registry& owner, std::string uri) {
    mpv_stream_cb_info info{};
    assert(Registry::Open(&owner, uri.data(), &info) == 0);
    return info;
}
static void WaitForStall(int previous) {
    const auto until = std::chrono::steady_clock::now() + 2s;
    while (started == previous && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(1ms);
    assert(started > previous);
}
int main() {
    Registry owner;
    auto ticket = owner.Stage("SMB://raw:password@127.0.0.1:1445/%E6%A0%87%E9%A2%98/中文/a%20%23%3F%25+.mkv",
                              "header-user", "header:secret");
    assert(ticket.find("vidallsmb://") == 0 && ticket.find_first_not_of("0123456789", 12) == std::string::npos);
    auto cb = Open(owner, ticket);
    assert(cb.size_fn(cb.cookie) == kSize);
    assert(cb.seek_fn(cb.cookie, 0) == 0);
    char bytes[4096];
    assert(cb.read_fn(cb.cookie, bytes, sizeof(bytes)) == sizeof(bytes) && bytes[1] == 1);
    const int firstRead = reads;
    assert(cb.seek_fn(cb.cookie, 100) == 100);
    assert(cb.read_fn(cb.cookie, bytes, sizeof(bytes)) == sizeof(bytes) && bytes[0] == 100);
    assert(reads == firstRead);
    assert(cb.seek_fn(cb.cookie, kSize - 3) == kSize - 3);
    assert(cb.read_fn(cb.cookie, bytes, sizeof(bytes)) == 3);
    assert(cb.read_fn(cb.cookie, bytes, 1) == 0);
    assert(cb.seek_fn(cb.cookie, -1) < 0);
    cb.close_fn(cb.cookie);
    assert(live == 0 && closes == 1);
    auto auth = Open(owner, owner.Stage("smb://u%40x:p%3Ax@127.0.0.1:1445/userinfo/file.mkv", "", ""));
    auth.close_fn(auth.cookie);
    for (const auto* bad : {"", "smb://", "smb://host:/s/f", "smb://host:65536/s/f", "smb://host/s/f?x=1",
                            "smb://host/share", "smb://host/s/%00", "smb://host/s/%2e%2e", "smb://host/s/a%2fb",
                            "smb://host/s/%ZZ", "smb://host/s/f#suffix", "smb://host//file"}) {
        assert(owner.Stage(bad, "", "").empty());
    }
    mpv_stream_cb_info failed{};
    auto denied = owner.Stage(Uri("denied/file.mkv"), "", "");
    assert(Registry::Open(&owner, denied.data(), &failed) == MPV_ERROR_LOADING_FAILED && live == 0);

    int previous = started;
    auto opening = owner.Stage(Uri("stall-open/file.mkv"), "", "");
    auto openFuture = std::async(std::launch::async, [&]{ return Registry::Open(&owner, opening.data(), &failed); });
    WaitForStall(previous);
    auto next = owner.Stage(Uri("guest/file.mkv"), "", "");
    assert(openFuture.wait_for(500ms) == std::future_status::ready);
    assert(openFuture.get() == MPV_ERROR_LOADING_FAILED && live == 0);
    assert(Registry::Open(&owner, opening.data(), &failed) == MPV_ERROR_LOADING_FAILED);
    assert(Registry::Open(&owner, ticket.data(), &failed) == MPV_ERROR_LOADING_FAILED);
    auto nextStream = Open(owner, next);
    nextStream.close_fn(nextStream.cookie);

    previous = started;
    auto stalled = Open(owner, owner.Stage(Uri("guest/stall-read.mkv"), "", ""));
    auto readFuture = std::async(std::launch::async, [&]{ return stalled.read_fn(stalled.cookie, bytes, 32); });
    WaitForStall(previous);
    stalled.cancel_fn(stalled.cookie);
    assert(readFuture.wait_for(500ms) == std::future_status::ready && readFuture.get() == -1);
    assert(stalled.seek_fn(stalled.cookie, 0) < 0);
    stalled.close_fn(stalled.cookie);
    assert(live == 0);

    std::vector<std::thread> threads;
    for (int i = 0; i < 6; ++i) threads.emplace_back([]{
        Registry concurrent;
        for (int j = 0; j < 30; ++j) {
            auto a = Open(concurrent, concurrent.Stage(Uri("guest/file.mkv"), "", ""));
            auto b = Open(concurrent, concurrent.Stage(Uri("guest/file.mkv"), "", ""));
            char byte = -1;
            assert(a.read_fn(a.cookie, &byte, 1) == -1);
            a.close_fn(a.cookie);
            assert(b.read_fn(b.cookie, &byte, 1) == 1 && byte == 0);
            concurrent.Revoke();
            assert(b.read_fn(b.cookie, &byte, 1) == -1);
            b.close_fn(b.cookie);
        }
    });
    for (auto& thread : threads) thread.join();
    assert(live == 0);
}
