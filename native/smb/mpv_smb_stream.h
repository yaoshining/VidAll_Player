#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <mpv/stream_cb.h>

namespace vidall::smb {

bool IsSmbUri(std::string_view uri);
struct LoadTicket;

// 实例私有，生命周期须覆盖 mpv_terminate_destroy。票据持有数据，mpv 只看到其编号。
class Registry {
public:
    static constexpr const char* kProtocol = "vidallsmb";
    std::string Stage(std::string_view uri, std::string_view user, std::string_view password);
    void Revoke();
    static int Open(void* registry, char* uri, mpv_stream_cb_info* info) noexcept;

private:
    std::mutex mutex_;
    std::shared_ptr<LoadTicket> current_;
    std::uint64_t next_ = 0;
};

} // namespace vidall::smb
