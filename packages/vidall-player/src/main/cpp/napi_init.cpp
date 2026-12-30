#include <napi/native_api.h>
#include <hilog/log.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unistd.h>
#include <sys/mman.h>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <functional>
#include "process_runtime.h"
#include "fault_message.h"
#include "work_budget.h"
#include "event_mailbox.h"
#include "environment_lifetime.h"
#include "session_isolation.h"

#if VIDALL_MPV_AVAILABLE
#include <ace/xcomponent/native_interface_xcomponent.h>
#include <mpv/client.h>
#include "webdav_https_trust_ffmpeg.h"
#include "mpv_smb_stream.h"
#include <dlfcn.h>
#include "../../../../../native/diagnostics/diagnostics.h"
#include "../../../../../native/mpv/host_hw_output_api.h"
#include "../../../../../native/mpv/host_dv_output_api.h"
#include <mpv/render.h>
#include <mpv/render_gl.h>
#include <native_window/external_window.h>
#include <native_buffer/native_buffer.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include "render_backend_policy.h"
#include "release_fence.h"
#include "session_isolation.h"
#include "session_budget.h"
#endif

#undef LOG_TAG
#define LOG_TAG "VidAllPlayerNative"
#undef LOG_DOMAIN
#define LOG_DOMAIN 0xD001

namespace {

// issue #77：把 RenderBackend 枚举映射为 videoParams 消息末尾的纯值字段
// （vulkan/opengles/software/unavailable，供 App 端结合 index 0 判断 DV 与渲染后端）。
// 该值真实反映 Initialize() 中 SelectRenderBackend() 的结果（renderBackend_），非硬编码。
// 仅在 VIDALL_MPV_AVAILABLE=1（arm64-v8a）时编译：此函数引用 vidall::render::RenderBackend，
// 而 render_backend_policy.h 只在上述宏下包含；x86_64（=0）仅 NAPI probe，不含此类逻辑。
#if VIDALL_MPV_AVAILABLE
std::string RenderBackendName(vidall::render::RenderBackend backend)
{
    using vidall::render::RenderBackend;
    switch (backend) {
        case RenderBackend::Vulkan: return "vulkan";
        case RenderBackend::OpenGles: return "opengles";
        case RenderBackend::Software: return "software";
        case RenderBackend::Unavailable: break;
    }
    return "unavailable";
}
#endif

struct NativeResult {
    bool ok;
    std::uint64_t handle;
    const char* code;
};

bool Check(napi_env env, napi_status status, const char* operation)
{
    if (status == napi_ok) return true;
    napi_throw_error(env, nullptr, operation);
    return false;
}

napi_value CreateString(napi_env env, const std::string& value)
{
    napi_value result = nullptr;
    napi_create_string_utf8(env, value.c_str(), NAPI_AUTO_LENGTH, &result);
    return result;
}

napi_value CreateResult(napi_env env, NativeResult nativeResult)
{
    napi_value result = nullptr;
    napi_value ok = nullptr;
    napi_value handle = nullptr;
    napi_value code = nullptr;
    if (!Check(env, napi_create_object(env, &result), "Failed to create native result.") ||
        !Check(env, napi_get_boolean(env, nativeResult.ok, &ok), "Failed to create result flag.") ||
        !Check(env, napi_create_int64(env, static_cast<int64_t>(nativeResult.handle), &handle), "Failed to create session handle.") ||
        !Check(env, napi_create_string_utf8(env, nativeResult.code, NAPI_AUTO_LENGTH, &code), "Failed to create result code.") ||
        !Check(env, napi_set_named_property(env, result, "ok", ok), "Failed to set result flag.") ||
        !Check(env, napi_set_named_property(env, result, "handle", handle), "Failed to set session handle.") ||
        !Check(env, napi_set_named_property(env, result, "code", code), "Failed to set result code.")) {
        return nullptr;
    }
    return result;
}

bool ReadString(napi_env env, napi_value value, std::string& output)
{
    size_t length = 0;
    if (value == nullptr || napi_get_value_string_utf8(env, value, nullptr, 0, &length) != napi_ok) return false;
    output.assign(length + 1, '\0');
    if (napi_get_value_string_utf8(env, value, output.data(), output.size(), &length) != napi_ok) return false;
    output.resize(length);
    return true;
}

bool GetArguments(napi_env env, napi_callback_info info, size_t requested, napi_value* args, size_t& argc)
{
    argc = requested;
    return Check(env, napi_get_cb_info(env, info, &argc, args, nullptr, nullptr), "Failed to read native arguments.");
}

bool ReadHandle(napi_env env, napi_value value, std::uint64_t& output)
{
    int64_t handle = 0;
    return value != nullptr && napi_get_value_int64(env, value, &handle) == napi_ok && handle > 0 &&
        ((output = static_cast<std::uint64_t>(handle)), true);
}

#if VIDALL_MPV_AVAILABLE
// JSON 字符串转义：处理反斜杠和双引号，防止破坏 JSON 结构。
std::string EscapeJsonString(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\') { out += "\\\\"; }
        else if (c == '"') { out += "\\\""; }
        else if (c == '\n') { out += "\\n"; }
        else if (c == '\r') { out += "\\r"; }
        else if (c == '\t') { out += "\\t"; }
        else { out += c; }
    }
    return out;
}

// 将 mpv "track-list" 属性（MPV_FORMAT_NODE_ARRAY，元素为 MPV_FORMAT_NODE_MAP）编码为
// JSON 字符串上报给 ArkTS 层。每条轨道记录包含扩展元数据字段（codec/profile/level/
// bitrate/default/forced/ff-index/demux-channel-count/demux-channels 等）。
// 记录间以 \x1e（record separator）分隔作为去重键，完整 JSON 数组作为消息体。
// 保留 audio/sub/video 类型；ff-index 是源内 FFmpeg 流索引，不能用作 mpv aid/sid。
std::string EncodeTrackList(const mpv_node* node)
{
    if (node == nullptr || node->format != MPV_FORMAT_NODE_ARRAY || node->u.list == nullptr) return "";
    std::string json = "[";
    std::string dedupKey;
    const mpv_node_list* list = node->u.list;
    bool first = true;
    for (int i = 0; i < list->num; ++i) {
        const mpv_node& entry = list->values[i];
        if (entry.format != MPV_FORMAT_NODE_MAP || entry.u.list == nullptr) continue;
        const mpv_node_list* map = entry.u.list;
        // 收集字段
        int64_t id = -1;
        int64_t streamIndex = -1;
        std::string type;
        std::string lang;
        std::string title;
        int selected = 0;
        std::string codec;
        std::string profile;
        double level = 0;
        double bitrate = 0;
        int defaultTrack = 0;
        int forced = 0;
        double demuxFps = 0;
        double demuxSamplerate = 0;
        int64_t demuxChannelCount = 0;
        int64_t legacyDemuxChannelCount = 0;
        std::string demuxChannelLayout;
        int64_t demuxW = 0;
        int64_t demuxH = 0;
        for (int j = 0; j < map->num; ++j) {
            if (map->keys[j] == nullptr) continue;
            const std::string key = map->keys[j];
            const mpv_node& value = map->values[j];
            if (key == "id" && value.format == MPV_FORMAT_INT64) {
                id = value.u.int64;
            } else if (key == "ff-index" && value.format == MPV_FORMAT_INT64) {
                streamIndex = value.u.int64;
            } else if (key == "type" && value.format == MPV_FORMAT_STRING && value.u.string != nullptr) {
                type = value.u.string;
            } else if (key == "lang" && value.format == MPV_FORMAT_STRING && value.u.string != nullptr) {
                lang = value.u.string;
            } else if (key == "title" && value.format == MPV_FORMAT_STRING && value.u.string != nullptr) {
                title = value.u.string;
            } else if (key == "selected" && value.format == MPV_FORMAT_FLAG) {
                selected = value.u.flag;
            } else if (key == "codec" && value.format == MPV_FORMAT_STRING && value.u.string != nullptr) {
                codec = value.u.string;
            } else if (key == "profile" && value.format == MPV_FORMAT_STRING && value.u.string != nullptr) {
                profile = value.u.string;
            } else if (key == "level" && value.format == MPV_FORMAT_DOUBLE) {
                level = value.u.double_;
            } else if (key == "demux-bitrate" && value.format == MPV_FORMAT_INT64) {
                bitrate = static_cast<double>(value.u.int64);
            } else if (key == "demux-bitrate" && value.format == MPV_FORMAT_DOUBLE) {
                bitrate = value.u.double_;
            } else if (key == "default" && value.format == MPV_FORMAT_FLAG) {
                defaultTrack = value.u.flag;
            } else if (key == "forced" && value.format == MPV_FORMAT_FLAG) {
                forced = value.u.flag;
            } else if (key == "demux-fps" && value.format == MPV_FORMAT_DOUBLE) {
                demuxFps = value.u.double_;
            } else if (key == "demux-samplerate" && value.format == MPV_FORMAT_INT64) {
                demuxSamplerate = static_cast<double>(value.u.int64);
            } else if (key == "demux-samplerate" && value.format == MPV_FORMAT_DOUBLE) {
                demuxSamplerate = value.u.double_;
            } else if (key == "demux-channel-count" && value.format == MPV_FORMAT_INT64) {
                if (value.u.int64 > 0 && value.u.int64 <= INT32_MAX) demuxChannelCount = value.u.int64;
            } else if (key == "demux-channels" && value.format == MPV_FORMAT_STRING && value.u.string != nullptr) {
                demuxChannelLayout = value.u.string;
            } else if (key == "demux-channels" && value.format == MPV_FORMAT_DOUBLE) {
                // Historical numeric payload only. Never infer a count from a layout string.
                const double count = value.u.double_;
                if (std::isfinite(count) && count > 0 && count <= INT32_MAX && std::floor(count) == count)
                    legacyDemuxChannelCount = static_cast<int64_t>(count);
            } else if (key == "demux-w" && value.format == MPV_FORMAT_INT64) {
                demuxW = value.u.int64;
            } else if (key == "demux-h" && value.format == MPV_FORMAT_INT64) {
                demuxH = value.u.int64;
            }
        }
        if (id < 0 || (type != "audio" && type != "sub" && type != "video")) continue;
        // 去重键
        if (!dedupKey.empty()) dedupKey.push_back('\x1e');
        dedupKey += std::to_string(id) + "\x1f" + type + "\x1f" + lang + "\x1f" + title +
            "\x1f" + (selected ? "1" : "0") + "\x1f" + codec + "\x1f" + std::to_string(bitrate);
        // JSON 条目
        if (!first) json += ",";
        first = false;
        json += "{\"id\":" + std::to_string(id) +
            ",\"type\":\"" + type + "\"" +
            ",\"lang\":\"" + EscapeJsonString(lang) + "\"" +
            ",\"title\":\"" + EscapeJsonString(title) + "\"" +
            ",\"selected\":" + (selected ? "1" : "0") +
            ",\"default\":" + (defaultTrack ? "1" : "0") +
            ",\"forced\":" + (forced ? "1" : "0");
        if (streamIndex >= 0 && streamIndex <= INT32_MAX) json += ",\"ff_index\":" + std::to_string(streamIndex);
        if (!codec.empty()) json += ",\"codec\":\"" + EscapeJsonString(codec) + "\"";
        if (!profile.empty()) json += ",\"profile\":\"" + EscapeJsonString(profile) + "\"";
        if (level > 0) json += ",\"level\":" + std::to_string(static_cast<int>(level));
        if (bitrate > 0) json += ",\"bitrate\":" + std::to_string(static_cast<int64_t>(bitrate));
        if (type == "audio") {
            if (demuxSamplerate > 0) json += ",\"demux_samplerate\":" + std::to_string(static_cast<int>(demuxSamplerate));
            const int64_t count = demuxChannelCount > 0 ? demuxChannelCount : legacyDemuxChannelCount;
            if (count > 0) {
                // Backward-compatible numeric alias, plus unambiguous explicit count.
                json += ",\"demux_channels\":" + std::to_string(count);
                json += ",\"demux_channel_count\":" + std::to_string(count);
            }
            if (!demuxChannelLayout.empty()) json += ",\"demux_channel_layout\":\"" + EscapeJsonString(demuxChannelLayout) + "\"";
        }
        if (type == "video" && demuxFps > 0) {
            json += ",\"demux_fps\":" + std::to_string(demuxFps);
        }
        if (type == "video") {
            // 视频轨道分辨率与宽高比
            if (demuxW > 0 && demuxH > 0) {
                json += ",\"resolution\":\"" + std::to_string(demuxW) + "x" + std::to_string(demuxH) + "\"";
            }
        }
        json += "}";
    }
    json += "]";
    // 如果没有任何有效轨道，返回空字符串
    if (first) return "";
    // 拼接：去重键 + \x1f + JSON
    return dedupKey + "\x1f" + json;
}

// mpv GL 渲染所需的 GL 函数指针解析器：HarmonyOS EGL 的 eglGetProcAddress
// 能返回所有 ES3 扩展与核心函数指针，满足 mpv render_gl 的需求。
#if VIDALL_MPV_AVAILABLE
static void* MpvGlGetProcAddress(void* /*ctx*/, const char* name)
{
    return reinterpret_cast<void*>(eglGetProcAddress(name));
}
#endif

class NativeSession {
    std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment_;
    const std::uint64_t runtimeGeneration_ = vidall::runtime::CaptureGeneration();
    bool compatible_ = false;
    std::atomic<bool> eventDeliveryFailed_{false};
    // 首先构造、最后销毁，确保 mpv、线程及 Surface 释放后才归还预算。
    std::shared_ptr<vidall::runtime::SessionBudget> budget_;
public:
    std::uint64_t RuntimeGeneration() const { return runtimeGeneration_; }
    bool IsRecoverySession() const { return runtimeGeneration_ > 1 && compatible_; }
    const char* RuntimeAdmissionError() const {
        return vidall::runtime::SessionAdmissionError(runtimeGeneration_, compatible_);
    }
    const char* OperationAdmissionError() const {
        if (const char* error = RuntimeAdmissionError()) return error;
        return eventDeliveryFailed_.load() ? "PLAYER_EVENT_QUEUE_FULL" : nullptr;
    }
    void SetEnvironment(std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment) { environment_ = std::move(environment); }
    std::shared_ptr<vidall::runtime::EnvironmentLifetime> Environment() const { return environment_; }
    void SetExecutor(std::shared_ptr<vidall::runtime::SessionIsolation> executor) { executor_ = std::move(executor); }
    void SetBudget(std::shared_ptr<vidall::runtime::SessionBudget> budget) { budget_ = std::move(budget); }
    struct Event {
        std::string type;
        std::string message;
        std::uint64_t epoch;
        std::uint64_t sequence;
        std::uint64_t generation;
        std::shared_ptr<vidall::runtime::SessionIsolation> isolation;
        std::shared_ptr<std::atomic<bool>> callbackOpen;
        std::uint64_t runtimeGeneration;
        bool compatible;
        std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment;
        std::shared_ptr<std::atomic<std::uint64_t>> hardwareFence;
        std::uint64_t hardwareRevision = 0;
    };
    using CallbackMailbox = vidall::runtime::EventMailbox<Event>;
    using CallbackTicket = std::shared_ptr<CallbackMailbox>;

    NativeSession()
        : player_(mpv_create(), mpv_terminate_destroy)
    {
    }

    ~NativeSession() { vidall::runtime::ParkIfTerminal(IsRecoverySession()); Release(); vidall::runtime::ParkIfTerminal(IsRecoverySession()); }

    bool Initialize(const std::string& fontsDir, const std::string& hwdec,
                    const std::string& toneMapping, const std::string& hdrComputePeak,
                    const std::string& playbackMode = "standard", bool perfObservation = false,
                    const std::string& hdrPeakTiming = "same-frame")
    {
        if (!player_ || (playbackMode != "standard" && playbackMode != "compatible") ||
            (hdrPeakTiming != "same-frame" && hdrPeakTiming != "delayed")) return false;
        if (mpv_stream_cb_add_ro(player_.get(), vidall::smb::Registry::kProtocol,
                                 &smb_, vidall::smb::Registry::Open) < 0) return false;
        const bool compatible = playbackMode == "compatible";
        compatible_ = compatible;
        hwPolicyDisabled_ = compatible || hwdec == "no";
        mpv_set_option_string(player_.get(), "terminal", "no");
        mpv_set_option_string(player_.get(), "config", "no");
        // Only explicit diagnostic sessions request the candidate-only option.
        // An older stable SDK still supports default sessions unchanged.
        if (perfObservation && mpv_set_option_string(player_.get(), "vidall-perf-observation", "yes") < 0)
            return false;
        // 宿主提供ArkUI控制层，关闭内置Lua控制台，避免隐藏控制台测量字体阻挡音频启动。
        // 字幕渲染及宿主显式字体配置不受影响。
        if (mpv_set_option_string(player_.get(), "load-console", "no") < 0) return false;
        // 兼容会话在初始化前固定软件渲染，不探测或升级 GPU 后端。
        // standard 沿用 vendor 栈门禁；库存在只用于选择，不能证明驱动永不故障。
        const bool vendorGpuStackAvailable = !compatible &&
            access("/vendor/lib64/chipsetsdk/libEGL_impl.so", R_OK) == 0;
        renderBackend_ = vidall::render::SelectRenderBackend(
            {vendorGpuStackAvailable, vendorGpuStackAvailable, true});
        if (renderBackend_ == vidall::render::RenderBackend::Vulkan) {
            mpv_set_option_string(player_.get(), "vo", "gpu-next");
            mpv_set_option_string(player_.get(), "gpu-api", "vulkan");
            mpv_set_option_string(player_.get(), "gpu-context", "ohosvk");
        } else {
            // 安全降级使用 libmpv render API；该路径先创建 SW context，再在 GLES 可用时升级。
            if (mpv_set_option_string(player_.get(), "vo", "libmpv") < 0) return false;
        }
        // Fresh-session opt-in only; unchanged same-frame default. Never substitute
        // disabled peak detection or a different renderer for this experiment.
        if (hdrPeakTiming == "delayed" &&
            (renderBackend_ != vidall::render::RenderBackend::Vulkan ||
             hdrComputePeak == "no" ||
             mpv_set_option_string(player_.get(), "allow-delayed-peak-detect", "yes") < 0))
            return false;
        // HDR tone mapping（issue #66）：vo_gpu_next 也支持 tone-mapping/hdr-compute-peak。
        // 显式下发缺省 bt.2390 + auto，让 HDR10(PQ)/HLG/BT.2020/DV 内容确定性 tone map 到 SDR。
        mpv_set_option_string(player_.get(), "tone-mapping", toneMapping.empty() ? "bt.2390" : toneMapping.c_str());
        mpv_set_option_string(player_.get(), "hdr-compute-peak", hdrComputePeak.empty() ? "auto" : hdrComputePeak.c_str());
        // 硬件解码：libmpv 编译时 --enable-ohcodec，链接 libnative_media_vdec.so。
        // hwdec 为空时保留 mpv 默认（软件解码）；"auto-safe" 自动选择 ohcodec 硬解后端，
        // 失败时回退软件解码；"no" 强制软件解码。
        std::string effectiveHwdec = compatible ? "no" : hwdec;
        if (compatible && mpv_set_option_string(player_.get(), "gpu-hwdec-interop", "no") < 0)
            return false;
        if (renderBackend_ == vidall::render::RenderBackend::Vulkan) {
            if (!hwdec.empty() && hwdec != "no") {
                isolation_ = vidall::runtime::SessionIsolation::Acquire();
                if (isolation_) {
                    if (mpv_set_option_string(player_.get(), "ohcodec-session-isolation", "yes") < 0)
                        return false;
                } else {
                    effectiveHwdec = "no";
                    OH_LOG_Print(LOG_APP, LOG_WARN, LOG_DOMAIN, LOG_TAG, "OHCodec session limit: software decode");
                }
            }
            if (!isolation_ && mpv_set_option_string(player_.get(), "gpu-hwdec-interop", "no") < 0)
                return false;
        }
        if (!effectiveHwdec.empty()) {
            if (mpv_set_option_string(player_.get(), "hwdec", effectiveHwdec.c_str()) < 0) return false;
            hardwareDecodingRequested_.store(effectiveHwdec != "no");
        }
        if (!fontsDir.empty()) {
            // HarmonyOS 沙箱内没有系统 fontconfig，libass 的 fontconfig provider 探测不到
            // 任何字体，导致字幕轨道被正确选中但完全不可见（无渲染文字）。改用 "none"
            // provider 并显式指定应用侧解包好的字体目录，让 libass 直接按目录匹配字体。
            mpv_set_option_string(player_.get(), "sub-font-provider", "none");
            mpv_set_option_string(player_.get(), "sub-fonts-dir", fontsDir.c_str());
            mpv_set_option_string(player_.get(), "osd-fonts-dir", fontsDir.c_str());
        }
        // 所有可阻塞的平台操作交给独立实例线程；软解不能长期占住 NAPI 共用池。
        if (isolation_) executor_ = isolation_;
        else if (!executor_) executor_ = vidall::runtime::SessionIsolation::Acquire(
            compatible ? vidall::runtime::SessionIsolation::Pool::Compatible :
                         vidall::runtime::SessionIsolation::Pool::Standard);
        if (!executor_) return false;
        // issue #73：mpv_initialize 推迟到首次 Attach() 时调用（见 Attach()），此处只建
        // handle 并设置 vo/gpu-api/tone-mapping 等"初始化前"选项，不调用 mpv_initialize。
        // vo_gpu_next 的 VO 在创建时读 --wid，而 wid 来自 XComponent surfaceId——它只在
        // Attach() 时才就绪。若在 Initialize() 就 mpv_initialize，会落在 VO 创建前无法
        // 提前注入 wid 的困境；改为首次 Attach 先把 surfaceId 以 wid 选项注入，再 init，
        // 使 VO 创建即拿到最新窗口（对会话复用「跳过冗余重建」场景更稳）。
        return true;
    }

    // issue #73：在首次 Attach() 里 mpv_initialize 成功后被调用一次，完成诊断日志、
    // 属性观察与事件线程的启动（原 Initialize() 的 post-init 块）。此时 wid 已作为
    // 选项在 mpv_initialize 前注入，VO 创建时即可读取到最新窗口。
    void FinalizeMpvInitialization()
    {
        // 诊断（issue #71）：请求 mpv 详细日志，经 MPV_EVENT_LOG_MESSAGE 转发到 hilog，
        // 便于真机查看 vo_gpu_next/ohosvk/Vulkan surface 初始化的真实结果或报错。
        mpv_request_log_messages(player_.get(), "v");
        // 输出当前 hwdec 设置，便于真机日志确认硬件解码策略已下发到 mpv。
        const char* hwdecValue = mpv_get_property_string(player_.get(), "hwdec");
        OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG, "hwdec configured: %{public}s", hwdecValue != nullptr ? hwdecValue : "(null)");
        // 输出生效的 HDR tone mapping 设置，便于真机日志确认 HDR 兜底配置已下发到 mpv。
        char* toneMappingValue = mpv_get_property_string(player_.get(), "tone-mapping");
        char* hdrComputePeakValue = mpv_get_property_string(player_.get(), "hdr-compute-peak");
        OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
            "hdr tone-mapping configured: tone-mapping=%{public}s hdr-compute-peak=%{public}s",
            toneMappingValue != nullptr ? toneMappingValue : "(null)",
            hdrComputePeakValue != nullptr ? hdrComputePeakValue : "(null)");
        if (toneMappingValue != nullptr) mpv_free(toneMappingValue);
        if (hdrComputePeakValue != nullptr) mpv_free(hdrComputePeakValue);
        // 观察 hwdec-current：mpv 在文件加载并选定解码器后会设置此属性，
        // 用于真机日志确认 ohcodec 硬件解码后端是否真正激活（空串=软解）。
        mpv_observe_property(player_.get(), 0, "hwdec-current", MPV_FORMAT_STRING);
        // 观察 dwidth/dheight（已包含旋转与像素宽高比修正后的显示尺寸），
        // 用于向 ArkTS 层上报真实视频宽高比，避免画面被拉伸。
        mpv_observe_property(player_.get(), 0, "dwidth", MPV_FORMAT_INT64);
        mpv_observe_property(player_.get(), 0, "dheight", MPV_FORMAT_INT64);
        // 观察 pause 属性变化，用于在暂停/恢复播放时向 ArkTS 层上报状态，
        // 使 playerSession 状态机能正确在 playing <-> paused 间迁移。
        mpv_observe_property(player_.get(), 0, "pause", MPV_FORMAT_FLAG);
        // 观察 track-list，用于向 ArkTS 层上报媒体内嵌的音轨/字幕轨道元数据
        // （之前的最小 libmpv bridge 从未枚举过内嵌轨道，导致音轨/字幕选择功能形同虚设）。
        mpv_observe_property(player_.get(), 0, "track-list", MPV_FORMAT_NODE);
        // 观察 sub-text：mpv 内部按当前播放位置解析出的当前字幕行纯文本
        // （与 libass 渲染到视频帧内是否可见完全无关），用于向 ArkTS/消费方
        // 提供一条不依赖软件渲染合成管线的字幕文本通道，供上层自行展示
        // （例如 entry 调试页面的字幕条，或 vidall-tv 等消费方的自绘字幕 UI）。
        mpv_observe_property(player_.get(), 0, "sub-text", MPV_FORMAT_STRING);
        // 观察 video-params：mpv 上报的视频色彩与格式元数据（像素格式/位深度/
        // 基色/传输/色偏矩阵/视频范围/旋转/宽高比/隔行扫描），用于向 ArkTS 层
        // 暴露与系统 AVPlayer 对等的视频参数详情。
        mpv_observe_property(player_.get(), 0, "video-params", MPV_FORMAT_NODE);
        // 观察 container-fps：mpv 上报的容器帧率，用于 videoParams.fps 字段。
        mpv_observe_property(player_.get(), 0, "container-fps", MPV_FORMAT_DOUBLE);
        // 观察 audio-params：mpv 上报的音频输出格式（采样率/声道布局/声道数/采样格式），
        // 用于向 ArkTS 层暴露与系统 AVPlayer 对等的音频参数详情。声道布局字符串
        // （如 "stereo"/"5.1"）只存在于 audio-params，track-list 仅有数字声道数。
        mpv_observe_property(player_.get(), 0, "audio-params", MPV_FORMAT_NODE);
        // 观察 video-bitrate/audio-bitrate：实时解码码率，用于元数据弹层显示。
        // 某些容器（如 MKV）不报告 demux-bitrate（track-list 中为 0），需要用
        // 实时码率作为替代数据源。
        mpv_observe_property(player_.get(), 0, "video-bitrate", MPV_FORMAT_DOUBLE);
        mpv_observe_property(player_.get(), 0, "audio-bitrate", MPV_FORMAT_DOUBLE);
        // 观察 time-pos/duration：mpv 上报的当前播放位置与媒体总时长（秒），
        // 用于向 ArkTS 层周期性 emit 'position' 事件（VidAll_TV 进度条/续播依赖
        // 的 IPlayer.onTimeUpdate 契约）。ArkTS 侧再做 100ms 节流避免事件洪泛。
        mpv_observe_property(player_.get(), 0, "time-pos", MPV_FORMAT_DOUBLE);
        mpv_observe_property(player_.get(), 0, "duration", MPV_FORMAT_DOUBLE);
        eventThread_ = std::thread(&NativeSession::EventLoop, this, player_.get());
    }

    NativeResult Attach(const std::string& surfaceId, std::uint64_t generation, int width, int height, std::uint64_t handle)
    {
        if (surfaceId.empty() || generation == 0 || width <= 0 || height <= 0) return {false, handle, "INPUT_INVALID"};
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (hwObservationBound_ && generation_.load()) {
            ControlHardwareObservation(MPV_HOST_HW_DETACH, handle, eventEpoch_.load(), generation_.load());
            hwObservationBound_ = false;
        }
        StopRendererLocked();
        surfaceSessionHandle_ = handle;
        surfaceId_ = surfaceId;
        generation_ = generation;
        width_ = width;
        height_ = height;
        rendererReady_ = false;
        rendererFailed_ = false;
        rendererFailureCode_ = "SURFACE_UNAVAILABLE";
        stopRenderer_ = false;
        // issue #73：mpv_initialize 推迟到首次 Attach，且必须在 init 前把 XComponent
        // surfaceId 以 wid 选项注入——vo_gpu_next 的 VO（vo_ohos_init）创建时读 --wid 建
        // OHNativeWindow + Vulkan surface。若等 RenderLoop 运行时 mpv_set_property，会话
        // 复用「跳过冗余重建」时 VO 可能早已按旧窗口创建（或注入晚于 VO 创建），导致
        // vo_gpu_next 拿不到最新窗口。由此 native 内闭环，不依赖 ArkTS 提前重排 surfaceId。
        // 首次 init 后（mpvInitialized_），复用场景的后续 Attach 仍由 RenderLoop 的运行时
        // wid 兜底。
        if (!mpvInitialized_) {
            mpv_set_option_string(player_.get(), "wid", surfaceId.c_str());
            if (mpv_initialize(player_.get()) < 0) return {false, handle, "NATIVE_PLAYBACK_FAILED"};
            FinalizeMpvInitialization();
            mpvInitialized_ = true;
        }
        renderThread_ = std::thread(&NativeSession::RenderLoop, this);
        std::unique_lock<std::mutex> readyLock(rendererMutex_);
        rendererReadyCv_.wait_for(readyLock, std::chrono::seconds(3), [this] { return rendererReady_ || rendererFailed_; });
        if (rendererReady_) {
            std::uint64_t nativeSurfaceId = 0;
            try {
                if (std::all_of(surfaceId.begin(), surfaceId.end(), [](char c) { return c >= '0' && c <= '9'; }))
                    nativeSurfaceId = std::stoull(surfaceId);
            } catch (...) {}
            hwObservationBound_ = ControlHardwareObservation(MPV_HOST_HW_ATTACH, handle,
                eventEpoch_.load(), generation, nativeSurfaceId);
            hwObservationEverBound_ = hwObservationEverBound_ || hwObservationBound_;
        }
        return rendererReady_ ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, rendererFailureCode_};
    }

    NativeResult Resize(std::uint64_t generation, int width, int height, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (generation != generation_ || width <= 0 || height <= 0 || !rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (hwObservationBound_) ControlHardwareObservation(MPV_HOST_HW_RESIZE, handle, eventEpoch_.load(), generation);
        // Vulkan 的本地循环已返回，由 mpv core → VO 线程更新 swapchain。
        // 此处只持有 lifecycleMutex_，不持 rendererMutex_；Detach/Release 不能销毁窗口。
        if (renderBackend_ == vidall::render::RenderBackend::Vulkan) {
            if (window_ == nullptr) return {false, handle, "SURFACE_UNAVAILABLE"};
            int geometryRc = OH_NativeWindow_NativeWindowHandleOpt(window_, SET_BUFFER_GEOMETRY, width, height);
            if (geometryRc != 0) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "SurfaceResize session=%{public}llu generation=%{public}llu backend=vulkan requested=%{public}dx%{public}d geometryRc=%{public}d",
                    static_cast<unsigned long long>(handle), static_cast<unsigned long long>(generation), width, height, geometryRc);
                return {false, handle, "SURFACE_UNAVAILABLE"};
            }
            std::string size = std::to_string(width) + "x" + std::to_string(height);
            int resizeRc = mpv_set_property_string(player_.get(), "ohos-surface-size", size.c_str());
            OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                "SurfaceResize session=%{public}llu generation=%{public}llu backend=vulkan requested=%{public}dx%{public}d geometryRc=%{public}d propertyRc=%{public}d actual=unavailable",
                static_cast<unsigned long long>(handle), static_cast<unsigned long long>(generation), width, height, geometryRc, resizeRc);
            if (resizeRc < 0) {
                // 部分成功须恢复窗口；回滚失败则禁止后续播放/resize，交由重新 Attach 恢复。
                int rollbackRc = OH_NativeWindow_NativeWindowHandleOpt(
                    window_, SET_BUFFER_GEOMETRY, width_.load(), height_.load());
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "SurfaceResize session=%{public}llu generation=%{public}llu backend=vulkan rollbackRc=%{public}d",
                    static_cast<unsigned long long>(handle), static_cast<unsigned long long>(generation), rollbackRc);
                if (rollbackRc != 0) {
                    std::lock_guard<std::mutex> renderLock(rendererMutex_);
                    rendererReady_ = false;
                }
                return {false, handle, "SURFACE_UNAVAILABLE"};
            }
            width_ = width;
            height_ = height;
            // VO 报告的输出尺寸可与期望值对照；0/失败表示尚无已配置的视频输出。
            // 该读回不是 GPU 完成栅栏，不能据此宣称新帧已显示。
            int64_t outputWidth = 0, outputHeight = 0;
            int widthRc = mpv_get_property(player_.get(), "osd-width", MPV_FORMAT_INT64, &outputWidth);
            int heightRc = mpv_get_property(player_.get(), "osd-height", MPV_FORMAT_INT64, &outputHeight);
            OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                "SurfaceResize session=%{public}llu generation=%{public}llu backend=vulkan voReported=%{public}lldx%{public}lld readbackRc=%{public}d/%{public}d",
                static_cast<unsigned long long>(handle), static_cast<unsigned long long>(generation),
                static_cast<long long>(outputWidth), static_cast<long long>(outputHeight), widthRc, heightRc);
            return {true, handle, "OK"};
        }
        {
            // 与渲染循环成对交换尺寸，避免连续旋转时混用两次回调的宽高。
            std::lock_guard<std::mutex> renderLock(rendererMutex_);
            if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
            width_ = width;
            height_ = height;
            geometryDirty_ = true;
            renderRequested_ = true;
        }
        renderCondition_.notify_one();
        return {true, handle, "OK"};
    }

    NativeResult Detach(std::uint64_t generation, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (generation != generation_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (hwObservationBound_) ControlHardwareObservation(MPV_HOST_HW_DETACH, handle, eventEpoch_.load(), generation);
        hwObservationBound_ = false;
        StopRendererLocked();
        generation_ = 0;
        return {true, handle, "OK"};
    }

    NativeResult Load(const std::string& uri, const std::string& headerFields,
                       const std::string& smbUsername, const std::string& smbPassword, std::uint64_t handle,
                       std::uint64_t loadGeneration = 0,
                       const std::string& trustOrigin = "", const std::string& certificatePemPath = "",
                       const std::string& certificatePemSha256 = "", const std::string& certificateDerSha256 = "",
                       const std::string& peerName = "", const std::string& ignoreMode = "",
                       const std::string& ignoreOrigin = "")
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        // 证书 pin 与显式例外互斥，只作用于本次直接 HTTPS 文件。
        vidall::network::WebDavTrustOptions trust;
        const bool exceptionRequested = !ignoreMode.empty() || !ignoreOrigin.empty();
        if (exceptionRequested) {
            if (!trustOrigin.empty() || !certificatePemPath.empty() || !certificatePemSha256.empty() ||
                !certificateDerSha256.empty() || !peerName.empty() ||
                !vidall::network::makeWebDavIgnoreOptions(uri, ignoreMode, ignoreOrigin, headerFields, trust))
                return {false, handle, "WEBDAV_TLS_TRUST_INVALID"};
        } else if (!vidall::network::makeWebDavTrustOptions(uri, trustOrigin, certificatePemPath,
                certificatePemSha256, certificateDerSha256, peerName, headerFields, trust)) {
            return {false, handle, "WEBDAV_TLS_TRUST_INVALID"};
        }
        if (trust.enabled && (!smbUsername.empty() || !smbPassword.empty() ||
                (!trust.ignoreCertificate && !vidall::network::verifiedCertificateFile(certificatePemPath, certificatePemSha256, certificateDerSha256))))
            return {false, handle, "WEBDAV_TLS_TRUST_INVALID"};
        if (trust.enabled && (!(trust.ignoreCertificate ? vidall::network::supportsScopedWebDavIgnore() :
                vidall::network::supportsVerifiedWebDavTls()) ||
                !vidall::network::supportsWebDavDemuxer(trust.format)))
            return {false, handle, "WEBDAV_TLS_TRUST_UNAVAILABLE"};
        // 被排队拒绝的加载可形成空洞；显式代避免两端计数错位。
        const auto request = BeginCompletion(loadGeneration);
        if (!request) return {false, handle, "INPUT_INVALID"};
        hwObservationMediaActive_ = false;
        positionActive_ = false;
        if (!rendererReady_ || uri.empty()) {
            InvalidateCompletion();
            return {false, handle, uri.empty() ? "INPUT_INVALID" : "SURFACE_UNAVAILABLE"};
        }
        // 按 URI scheme 路由（含匿名 SMB）。只把不含源地址或凭据的票据交给 mpv，
        // 解析或 libsmb2 打开失败不得回退到原 SMB URI / FFmpeg libsmbclient。
        const bool isSmb = vidall::smb::IsSmbUri(uri);
        std::string smbUri;
        if (isSmb) {
            smbUri = smb_.Stage(uri, smbUsername, smbPassword);
            if (smbUri.empty()) {
                InvalidateCompletion();
                return {false, handle, "INPUT_INVALID"};
            }
        } else {
            smb_.Revoke();
        }
        mpv_set_option_string(player_.get(), "http-header-fields", isSmb ? "" : headerFields.c_str());
        // COMMAND_REPLY / END_FILE 必须在 preparing 入队之后才能交付。
        std::lock_guard<std::mutex> terminalLock(completionMutex_);
        const char* ordinaryCommand[] = {"loadfile", isSmb ? smbUri.c_str() : uri.c_str(), "replace", nullptr};
        // 只对已校验的原始 HTTPS URI 生成内部 lavf 前缀，避免其它 stream backend 忽略 FFmpeg 约束。
        const std::string trustedUri = trust.enabled ? "lavf://" + uri : "";
        const char* trustedCommand[] = {"loadfile", trustedUri.c_str(), "replace", "-1", trust.fileOptions.c_str(), nullptr};
        const char** command = trust.enabled ? trustedCommand : ordinaryCommand;
        completionWebDavTrust_ = trust.enabled;
        const bool previousWebDavRestriction = webDavTrustRestricted_.load();
        // 新的普通加载必须确认自己的 FILE_LOADED 后才解除旧受限媒体的外部命令保护。
        if (trust.enabled) webDavTrustRestricted_ = true;
        using HostLoad = int (*)(mpv_handle*, std::uint64_t, std::uint64_t, const char**);
        static const auto hostLoad = reinterpret_cast<HostLoad>(vidall::runtime::ResolveMpvSymbol("mpv_host_loadfile_async"));
        if (hwObservationBound_ && hostLoad)
            ControlHardwareObservation(MPV_HOST_HW_LOAD, handle, request, generation_.load());
        const int submitted = hostLoad ? hostLoad(player_.get(), request, handle, command) :
            mpv_command_async(player_.get(), request, command);
        if (submitted < 0) {
            smb_.Revoke();
            completionEpoch_ = 0;
            webDavTrustRestricted_ = previousWebDavRestriction;
            return {false, handle, "NATIVE_PLAYBACK_FAILED"};
        }
        diagnosticsStopped_ = false;
        // 仅命令回复绑定的当前 playlist_entry_id 已 FILE_LOADED 后激活观测。
        firstFrameSent_ = false;
        // 抑制旧文件残留 time-pos：在新文件 FILE_LOADED 之前不派发 position，
        // 避免旧媒体进度携带新 eventEpoch_ 误报到 ArkTS。
        positionActive_ = false;
        Dispatch("state", "preparing");
        return {true, handle, "OK"};
    }

    NativeResult Play(std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (mpv_set_property_string(player_.get(), "pause", "no") < 0) return {false, handle, "NATIVE_PLAYBACK_FAILED"};
        return {true, handle, "OK"};
    }

    NativeResult Pause(std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (mpv_set_property_string(player_.get(), "pause", "yes") < 0) return {false, handle, "NATIVE_PLAYBACK_FAILED"};
        return {true, handle, "OK"};
    }

    NativeResult SeekRelative(double seconds, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (hwObservationBound_) ControlHardwareObservation(MPV_HOST_HW_SEEK, handle, eventEpoch_.load(), generation_.load());
        const std::string secondsStr = std::to_string(seconds);
        const char* command[] = {"seek", secondsStr.c_str(), "relative", nullptr};
        return mpv_command_async(player_.get(), 0, command) >= 0
            ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, "NATIVE_PLAYBACK_FAILED"};
    }

    NativeResult SeekPercent(double percent, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (hwObservationBound_) ControlHardwareObservation(MPV_HOST_HW_SEEK, handle, eventEpoch_.load(), generation_.load());
        const std::string percentStr = std::to_string(percent);
        const char* command[] = {"seek", percentStr.c_str(), "absolute-percent", nullptr};
        return mpv_command_async(player_.get(), 0, command) >= 0
            ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, "NATIVE_PLAYBACK_FAILED"};
    }

    NativeResult SetRate(double rate, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        const std::string rateStr = std::to_string(rate);
        return mpv_set_property_string(player_.get(), "speed", rateStr.c_str()) >= 0
            ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, "NATIVE_PLAYBACK_FAILED"};
    }

    // 通用 mpv 字符串属性设置接口，供上层动态控制 sid、sub-visibility 等属性。
    NativeResult SetPropertyString(const std::string& property, const std::string& value, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (property.empty()) return {false, handle, "INPUT_INVALID"};
        if (webDavTrustRestricted_.load() && !vidall::network::safeTrustedPlaybackProperty(property))
            return {false, handle, "WEBDAV_TLS_SOURCE_RESTRICTED"};
        if (hwObservationBound_ && (property == "time-pos" || property == "playback-time" ||
            property == "percent-pos" || property == "chapter" || property == "edition"))
            ControlHardwareObservation(MPV_HOST_HW_SEEK, handle, eventEpoch_.load(), generation_.load());
        if (property == "wid" || property == "vo" || property == "hwdec" || property == "vid") {
            // A generic setter may bypass typed Surface/decoder policy. Do not
            // claim old proof after a user changed those options.
            hwObservationFaulted_ = true;
            hwPolicyKnown_ = false;
            hwEvidenceFence_->fetch_add(2);
        }
        return mpv_set_property_string(player_.get(), property.c_str(), value.c_str()) >= 0
            ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, "NATIVE_PLAYBACK_FAILED"};
    }

    NativeResult SetAudioFilter(const std::string& filter, std::uint64_t handle)
    {
        return SetPropertyString("af", filter, handle);
    }

    NativeResult SetVolume(double volume, std::uint64_t handle)
    {
        if (!std::isfinite(volume) || volume < 0 || volume > 100) return {false, handle, "INPUT_INVALID"};
        return SetPropertyString("volume", std::to_string(volume), handle);
    }

    // kind: "audio" -> mpv "aid"；"subtitle" -> mpv "sid"。trackId < 0 表示取消选择（"no"）。
    NativeResult SelectTrack(const std::string& kind, int64_t trackId, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        const char* property = kind == "subtitle" ? "sid" : "aid";
        const std::string value = trackId < 0 ? "no" : std::to_string(trackId);
        return mpv_set_property_string(player_.get(), property, value.c_str()) >= 0
            ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, "NATIVE_PLAYBACK_FAILED"};
    }

    // kind: "audio" -> mpv "audio-add"；"subtitle" -> mpv "sub-add"。
    NativeResult AddExternalTrack(const std::string& kind, const std::string& uri, std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        if (!rendererReady_) return {false, handle, "SURFACE_UNAVAILABLE"};
        if (uri.empty()) return {false, handle, "INPUT_INVALID"};
        if (webDavTrustRestricted_.load()) {
            std::lock_guard<std::mutex> mediaLock(completionMutex_);
            // 普通切源尚未由匹配的 FILE_LOADED 确认时，外部命令尚不能提交给旧受限媒体。
            if (webDavTrustRestricted_.load()) {
                const bool pendingOrdinary = completionEpoch_ != 0 && completionEpoch_ == eventEpoch_.load() &&
                                             !completionWebDavTrust_;
                return {false, handle, pendingOrdinary ? "WEBDAV_TLS_SOURCE_PENDING" : "WEBDAV_TLS_SOURCE_RESTRICTED"};
            }
        }
        const char* command[] = {kind == "subtitle" ? "sub-add" : "audio-add", uri.c_str(), nullptr};
        return mpv_command_async(player_.get(), 0, command) >= 0
            ? NativeResult{true, handle, "OK"} : NativeResult{false, handle, "NATIVE_PLAYBACK_FAILED"};
    }

    NativeResult Stop(std::uint64_t handle)
    {
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = RuntimeAdmissionError()) return {false, handle, error};
        if (released_) return {false, handle, "RELEASED"};
        // 先在 completionMutex_ 内撤销加载归属，迟到 FILE_LOADED 不得重新激活。
        // 窗口分离后仍须停止已初始化的播放器，且撤销尚未交付的结束事件。
        smb_.Revoke();
        InvalidateCompletion();
        hwObservationMediaActive_ = false;
        if (hwObservationBound_) ControlHardwareObservation(MPV_HOST_HW_STOP, handle, eventEpoch_.load(), generation_.load());
        if (!mpvInitialized_) return {false, handle, "SURFACE_UNAVAILABLE"};
        const char* command[] = {"stop", nullptr};
        if (mpv_command_async(player_.get(), 0, command) < 0) return {false, handle, "NATIVE_PLAYBACK_FAILED"};
        diagnosticsStopped_ = true;
        return {true, handle, "OK"};
    }

    NativeResult SetEventCallback(napi_env env, napi_value callback, std::uint64_t handle)
    {
        napi_valuetype type = napi_undefined;
        if (callback == nullptr || napi_typeof(env, callback, &type) != napi_ok || type != napi_function) return {false, handle, "INPUT_INVALID"};
        std::lock_guard<std::mutex> lock(callbackMutex_);
        if (const char* error = OperationAdmissionError()) return {false, handle, error};
        auto mailbox = CallbackMailbox::Acquire(IsRecoverySession());
        if (!mailbox) return {false, handle, "CALLBACK_RESOURCE_LIMIT"};
        auto open = std::make_shared<std::atomic<bool>>(true);
        auto lifetime = std::make_unique<CallbackTicket>(mailbox);
        CloseCallbackLocked();
        napi_value name = CreateString(env, "VidAllHarEvent");
        if (napi_create_threadsafe_function(env, callback, nullptr, name, 1, 1,
                lifetime.get(), FinalizeCallback, nullptr, CallCallback, &eventTsfn_) != napi_ok) {
            return {false, handle, "NATIVE_PLAYBACK_FAILED"};
        }
        lifetime.release(); // finalize 归还回调代额度，不依赖 Session 是否已销毁。
        callbackMailbox_ = std::move(mailbox);
        callbackOpen_ = std::move(open);
        return {true, handle, "OK"};
    }

    std::string Diagnostics(std::uint64_t handle)
    {
        using namespace vidall::diagnostics;
        if (const char* error = OperationAdmissionError()) throw std::runtime_error(error);
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (const char* error = OperationAdmissionError()) throw std::runtime_error(error);
        if (released_) throw std::runtime_error("DIAGNOSTICS_RELEASED");
        const auto started = std::chrono::steady_clock::now();
        const auto sampled = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto epoch = eventEpoch_.load();
        const auto generation = generation_.load();
        const bool active = positionActive_.load() && !diagnosticsStopped_;
        struct NodeGuard { mpv_node* p; ~NodeGuard() { mpv_free_node_contents(p); } };
        mpv_node cacheNode{};
        NodeGuard cacheGuard{&cacheNode};
        const int cacheResult = active ? mpv_get_property(player_.get(), "demuxer-cache-state", MPV_FORMAT_NODE, &cacheNode)
                                       : MPV_ERROR_PROPERTY_UNAVAILABLE;
        auto read = [this, &cacheNode, cacheResult](const Spec& spec) {
            const std::string source(spec.property);
            const std::string cachePrefix = "demuxer-cache-state/";
            if (source.compare(0, cachePrefix.size(), cachePrefix) == 0)
                return ConvertMapMember(spec, cacheResult, cacheNode, source.substr(cachePrefix.size()));
            if (spec.kind == Kind::Unsupported) return Field{"unsupported", "", "absent-in-locked-version"};
            if (spec.kind == Kind::Redacted) return Field{"unavailable", "", "redacted"};
            mpv_node node{};
            const int result = mpv_get_property(player_.get(), spec.property, MPV_FORMAT_NODE, &node);
            // mpv 节点所有权仅在当前调用内，任何转换分支（包括异常）都释放。
            NodeGuard guard{&node};
            return Convert(spec, result, node);
        };
        const Spec version{"mpvVersion", "mpv-version", Kind::Text, "text", 1, false};
        const auto versionField = read(version);
        std::string fields = "{";
        bool first = true;
        for (const auto& spec : properties) {
            if (!first) fields += ",";
            first = false;
            auto field = active ? read(spec) : Field{"unavailable", "", "media-not-ready"};
            fields += Quote(spec.key) + ":" + Json(spec, field);
        }
        const Spec backend{"renderBackend", "session.actual-render-backend", Kind::Text, "text", 1, false};
        std::string effective = RenderBackendName(renderBackend_);
        if (renderBackend_ != vidall::render::RenderBackend::Vulkan && isSwRenderer_.load()) effective = "software";
        fields += ",\"renderBackend\":" + Json(backend, generation > 0
            ? Field{"available", Quote(effective), ""} : Field{"unavailable", "", "no-surface"});
        for (const auto& dimension : {std::make_pair("surfaceWidth", width_.load()), std::make_pair("surfaceHeight", height_.load())}) {
            const Spec spec{dimension.first, "session.surface", Kind::Number, "px", 1, false};
            fields += "," + Quote(spec.key) + ":" + Json(spec, generation > 0
                ? Field{"available", std::to_string(dimension.second), ""} : Field{"unavailable", "", "no-surface"});
        }
        fields += "}";
        // 属性逐个读取而非同一媒体帧原子快照；结束/加载状态变化时拒绝混合结果。
        if (epoch != eventEpoch_.load() || active != (positionActive_.load() && !diagnosticsStopped_)) throw std::runtime_error("DIAGNOSTICS_STALE");
        const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        return "{\"schemaVersion\":1,\"sampledAtMs\":" + std::to_string(sampled) +
            ",\"collectionDurationMs\":" + std::to_string(duration) +
            ",\"sessionId\":" + Quote(std::to_string(handle)) + ",\"mediaGeneration\":" + std::to_string(epoch) +
            ",\"surfaceGeneration\":" + std::to_string(generation) + ",\"sdkVersion\":\"0.1.0\",\"mpvVersion\":" +
            Json(version, versionField) + ",\"fields\":" + fields + "}";
    }

    std::shared_ptr<vidall::runtime::SessionIsolation> Isolation() const { return isolation_; }
    std::shared_ptr<vidall::runtime::SessionIsolation> Executor() const { return executor_; }

    void CloseIsolatedCallbacks()
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        // 只封闭 JS 投递；原生事件线程必须继续观察关闭期间迟到的 owner 故障。
        // Release 在图形资源安全关闭后负责停止并 join 该线程。
        CloseCallbackLocked();
    }

    void Release()
    {
        vidall::runtime::ParkIfTerminal(IsRecoverySession());
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        vidall::runtime::ParkIfTerminal(IsRecoverySession());
        if (released_) return;
        smb_.Revoke();
        InvalidateCompletion();
        hwObservationMediaActive_ = false;
        if (hwObservationEverBound_) ControlHardwareObservation(MPV_HOST_HW_CLOSE,
            surfaceSessionHandle_.load(), eventEpoch_.load(), generation_.load());
        released_ = true;
        // gpu-next 的 VO 由 mpv 持有，最终 destroy 时客户端与事件线程已消失。
        // 先走正常的 VO 重配置关闭旧输出，让 mapper 的 owner 故障仍能被观察。
        // 此调用在实例执行器内；超时或隔离时保留整个调用栈及旧窗口，不强制回收。
        if (player_ && mpvInitialized_ && renderBackend_ == vidall::render::RenderBackend::Vulkan) {
            // 先正常关闭平台音频输出；否则 VO 隔离会留下持续运行的旧音频流。
            int rc = mpv_set_property_string(player_.get(), "ao", "null");
            if (rc >= 0) rc = mpv_set_property_string(player_.get(), "vo", "null");
            if (rc < 0) {
                vidall::runtime::RecordSessionFault(rc, 0, 0, 0);
                if (executor_) executor_->Quarantine();
                CloseIsolatedCallbacks();
                return;
            }
        }
        StopRendererLocked();
        vidall::runtime::ParkIfTerminal(IsRecoverySession());
        stopEvents_ = true;
        // mpv_wakeup only interrupts a wait; keep the handle alive until the waiter exits.
        if (player_) mpv_wakeup(player_.get());
        if (eventThread_.joinable()) eventThread_.join();
        vidall::runtime::ParkIfTerminal(IsRecoverySession());
        {
            std::lock_guard<std::mutex> callbackLock(callbackMutex_);
            CloseCallbackLocked();
        }
        vidall::runtime::ParkIfTerminal(IsRecoverySession());
        player_.reset();
        if (executor_) executor_->FinishedRelease();
    }

private:
    static void NotifyRender(void* context)
    {
        auto* session = static_cast<NativeSession*>(context);
        { std::lock_guard<std::mutex> lock(session->rendererMutex_); session->renderRequested_ = true; }
        session->renderCondition_.notify_one();
    }

    static void FinalizeCallback(napi_env, void* data, void*) {
        delete static_cast<CallbackTicket*>(data);
    }

    static void CallCallback(napi_env env, napi_value callback, void*, void* data)
    {
        std::unique_ptr<CallbackTicket> ticket(static_cast<CallbackTicket*>(data));
        if (!ticket || !*ticket) return;
        auto batch = (*ticket)->Take();
        if (env == nullptr || callback == nullptr) return;
        for (const auto& item : batch) {
            const auto* event = &item;
            if (event->environment && !event->environment->IsOpen()) continue;
            if (vidall::runtime::SessionAdmissionError(event->runtimeGeneration, event->compatible)) continue;
            // 排队事件可能比 Session 活得更久；不解引用 TSFN context 或已销毁对象。
            if (!event->callbackOpen || !event->callbackOpen->load()) continue;
            if (event->hardwareFence && event->hardwareFence->load() != event->hardwareRevision) continue;
            if (event->isolation && event->isolation->IsQuarantined() && event->type != "error") continue;
            napi_value payload = nullptr;
            napi_create_object(env, &payload);
            napi_set_named_property(env, payload, "type", CreateString(env, event->type));
            napi_set_named_property(env, payload, "message", CreateString(env, event->message));
            napi_value value = nullptr;
            napi_create_int64(env, static_cast<int64_t>(event->epoch), &value); napi_set_named_property(env, payload, "eventEpoch", value);
            napi_create_int64(env, static_cast<int64_t>(event->sequence), &value); napi_set_named_property(env, payload, "sequence", value);
            napi_create_int64(env, static_cast<int64_t>(event->generation), &value); napi_set_named_property(env, payload, "surfaceGeneration", value);
            napi_value ignored = nullptr;
            const auto status = napi_call_function(env, nullptr, callback, 1, &payload, &ignored);
            if (status == napi_pending_exception) {
                // 用户监听者的异常不能污染同一批次中后续 EOF/错误事件。
                napi_value exception = nullptr;
                napi_get_and_clear_last_exception(env, &exception);
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "Player event callback threw; exception cleared");
            } else if (status != napi_ok) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "Player event callback invocation failed");
            }
        }
    }

    // 调用方持 callbackMutex_；NAPI 只排一张唤醒票据，不等待 JS 消费者。
    void QueueEventLocked(const std::string& type, const std::string& message, std::uint64_t epoch,
                          std::uint64_t hardwareRevision = 0)
    {
        if (!callbackMailbox_ || eventDeliveryFailed_.load()) return;
        Event event{"", "", epoch, ++eventSequence_, generation_.load(), isolation_, callbackOpen_,
            runtimeGeneration_, compatible_, environment_, hardwareRevision ? hwEvidenceFence_ : nullptr,
            hardwareRevision};
        const auto result = callbackMailbox_->Push(std::move(event), type, message);
        if (result.failed) eventDeliveryFailed_.store(true);
        if (!result.wake) return;
        auto ticket = std::make_unique<CallbackTicket>(callbackMailbox_);
        if (napi_call_threadsafe_function(eventTsfn_, ticket.get(), napi_tsfn_nonblocking) == napi_ok) ticket.release();
        else {
            eventDeliveryFailed_.store(true);
            callbackMailbox_->Close();
            OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "Player callback wakeup unavailable");
        }
    }

    void Dispatch(const std::string& type, const std::string& message, std::uint64_t hardwareRevision = 0)
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        if ((isolation_ && isolation_->IsQuarantined() && type != "error") || released_ ||
            RuntimeAdmissionError() || eventTsfn_ == nullptr) {
            OH_LOG_Print(LOG_APP, LOG_WARN, LOG_DOMAIN, LOG_TAG,
                "Dispatch: dropped type=%{public}s message=%{public}s released=%{public}d tsfnNull=%{public}d",
                type.c_str(), message.c_str(), released_.load(), eventTsfn_ == nullptr);
            return;
        }
        QueueEventLocked(type, message, eventEpoch_.load(), hardwareRevision);
    }

    // 独立窄锁：Load/Stop/Release可持lifecycle锁进入；事件线程绝不反向取lifecycle锁。
    // 唯一嵌套为completion -> callback，只进行非阻塞TSFN投递，不等待MPV/UI。
    std::uint64_t BeginCompletion(std::uint64_t requested = 0)
    {
        std::lock_guard<std::mutex> lock(completionMutex_);
        const auto next = requested ? requested : eventEpoch_.load() + 1;
        if (next <= eventEpoch_.load() || next > 9007199254740991ULL) return 0;
        completionEpoch_ = next;
        eventEpoch_ = next;
        completionEntry_ = -1;
        completionReplied_ = false;
        completionEnded_.clear();
        eventSequence_ = 0;
        return completionEpoch_;
    }

    void InvalidateCompletion()
    {
        std::lock_guard<std::mutex> lock(completionMutex_);
        completionEpoch_ = 0;
        completionEntry_ = -1;
        completionEnded_.clear();
    }

    void CompletionReply(const mpv_event& event)
    {
        std::lock_guard<std::mutex> lock(completionMutex_);
        if (!completionEpoch_ || event.reply_userdata != completionEpoch_ || completionReplied_) return;
        completionReplied_ = true;
        const auto* command = static_cast<const mpv_event_command*>(event.data);
        int64_t entry = -1;
        int matches = 0;
        if (event.error < 0) {
            DispatchCompletion(MPV_END_FILE_REASON_ERROR);
            return;
        }
        if (command && command->result.format == MPV_FORMAT_NODE_MAP && command->result.u.list) {
            const auto* list = command->result.u.list;
            if (list->num >= 0 && list->num <= 64 && list->keys && list->values) {
                for (int i = 0; i < list->num; i++) {
                    if (list->keys[i] && std::strcmp(list->keys[i], "playlist_entry_id") == 0) {
                        ++matches;
                        if (list->values[i].format == MPV_FORMAT_INT64) entry = list->values[i].u.int64;
                    }
                }
            }
        }
        if (matches != 1 || entry <= 0) {
            completionEpoch_ = 0;
            return;
        }
        completionEntry_ = entry;
        for (const auto& end : completionEnded_) {
            if (end.playlist_entry_id == entry) {
                DispatchCompletion(end.reason);
                break;
            }
        }
        completionEnded_.clear();
    }

    void CompleteFile(const mpv_event_end_file* end)
    {
        std::lock_guard<std::mutex> lock(completionMutex_);
        if (!end || !completionEpoch_ || end->playlist_entry_id <= 0) return;
        if (completionReplied_) {
            if (end->playlist_entry_id == completionEntry_) DispatchCompletion(end->reason);
            return;
        }
        // 命令回复可能晚于 END_FILE。只保存各条目的首次结束原因。
        for (const auto& seen : completionEnded_) {
            if (seen.playlist_entry_id == end->playlist_entry_id) return;
        }
        if (completionEnded_.size() >= 8) {
            completionEpoch_ = 0;
            return;
        }
        completionEnded_.push_back(*end);
    }

    // 调用方持有 completionMutex_，使切源/停止与投递有确定的先后顺序。
    void DispatchCompletion(int reason)
    {
        const auto epoch = completionEpoch_;
        completionEpoch_ = 0;
        if (reason != MPV_END_FILE_REASON_EOF && reason != MPV_END_FILE_REASON_ERROR) return;
        std::lock_guard<std::mutex> lock(callbackMutex_);
        if (released_ || RuntimeAdmissionError() || !eventTsfn_ || epoch != eventEpoch_.load()) return;
        QueueEventLocked("fileEnd", reason == MPV_END_FILE_REASON_EOF ? "completed" : "error", epoch);
    }

    bool ControlHardwareObservation(std::uint32_t op, std::uint64_t session,
                                    std::uint64_t load, std::uint64_t surface, std::uint64_t nativeSurfaceId = 0)
    {
        // Called only under lifecycleMutex_. Odd revision means control in
        // progress; an event sampled before/during it cannot become new proof.
        hwEvidenceFence_->fetch_add(1);
        using Control = int (*)(mpv_handle*, std::uint32_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);
        static const auto control = reinterpret_cast<Control>(
            vidall::runtime::ResolveMpvSymbol("mpv_host_hw_output_control_v1"));
        const bool ok = !hwObservationFaulted_.load() && control && player_ &&
                        control(player_.get(), op, session, load, surface, nativeSurfaceId) >= 0;
        if (!ok) hwObservationFaulted_ = true;
        hwEvidenceFence_->fetch_add(1);
        return ok;
    }

    // 事件线程独占 loadedEntry；回复可能在 FILE_LOADED 前或后到达。
    // 只有当前加载命令回复确证的条目仍加载且未结束时，才允许查询实际提交证据。
    void RefreshHardwareObservation(std::int64_t loadedEntry)
    {
        std::lock_guard<std::mutex> lock(completionMutex_);
        const bool active = loadedEntry > 0 && completionEpoch_ != 0 &&
                            completionEpoch_ == eventEpoch_.load() && completionReplied_ &&
                            completionEntry_ == loadedEntry && !released_.load();
        if (hwObservationMediaActive_.exchange(active) != active)
            hwEvidenceFence_->fetch_add(2);
        if (active) webDavTrustRestricted_ = completionWebDavTrust_;
    }

    struct HardwareEvidence {
        std::string wire;
        std::uint64_t revision = 0;
        std::uint64_t observationEpoch = 0;
    };

    HardwareEvidence ReadHardwareEvidence(mpv_handle* player)
    {
        const auto revision = hwEvidenceFence_->load();
        const auto epoch = eventEpoch_.load();
        const auto surface = generation_.load();
        const auto session = surfaceSessionHandle_.load();
        HardwareEvidence result{"|hw1|unknown|0|0|0", revision};
        if ((revision & 1) || !epoch || !surface || !session || !positionActive_.load() ||
            !hwObservationMediaActive_.load() || released_.load())
            return result;

        auto encode = [&](const char* state, std::uint64_t observation) {
            result.observationEpoch = observation;
            result.wire = "|hw1|" + std::string(state) + "|" + std::to_string(epoch) +
                "|" + std::to_string(surface) + "|" + std::to_string(observation);
        };
        if (hwPolicyDisabled_.load() && hwPolicyKnown_.load()) {
            encode("policy-disabled", 0);
        } else if (!hwObservationFaulted_.load() &&
                   renderBackend_ == vidall::render::RenderBackend::Vulkan) {
            using Snapshot = int (*)(mpv_handle*, mpv_host_hw_output_record*);
            static const auto snapshot = reinterpret_cast<Snapshot>(
                vidall::runtime::ResolveMpvSymbol("mpv_host_hw_output_snapshot_v1"));
            mpv_host_hw_output_record record{};
            record.size = sizeof(record);
            record.abi_version = MPV_HOST_HW_OUTPUT_ABI_VERSION;
            if (snapshot && snapshot(player, &record) >= 0 &&
                record.size == sizeof(record) && record.abi_version == MPV_HOST_HW_OUTPUT_ABI_VERSION &&
                record.reserved == 0 && record.session_id == session && record.load_generation == epoch &&
                record.surface_generation == surface && record.observation_epoch && record.submit_serial) {
                if (record.state == MPV_HOST_HW_HARDWARE)
                    encode("hardware", record.observation_epoch);
                else if (record.state == MPV_HOST_HW_SOFTWARE)
                    encode("software", record.observation_epoch);
            }
        }
        if (revision != hwEvidenceFence_->load() || epoch != eventEpoch_.load() ||
            surface != generation_.load() || !hwObservationMediaActive_.load() || !positionActive_.load())
            return HardwareEvidence{"|hw1|unknown|0|0|0", revision};
        return result;
    }

    HardwareEvidence ReadPlaybackEvidence(mpv_handle* player)
    {
        // Every videoParams event is a full current snapshot: never carry old
        // DV observations across reset, source switch, seek or missing producer.
        auto result = ReadHardwareEvidence(player);
        const auto revision = result.revision;
        const auto epoch = eventEpoch_.load();
        const auto surface = generation_.load();
        const auto session = surfaceSessionHandle_.load();
        if ((revision & 1) || revision != hwEvidenceFence_->load() ||
            !epoch || !surface || !session || !positionActive_.load() ||
            !hwObservationMediaActive_.load() || released_.load() || hwObservationFaulted_.load() ||
            renderBackend_ != vidall::render::RenderBackend::Vulkan)
            return result;
        using Snapshot = int (*)(mpv_handle*, mpv_host_dv_output_record*);
        static const auto snapshot = reinterpret_cast<Snapshot>(
            vidall::runtime::ResolveMpvSymbol("mpv_host_dv_output_snapshot_v1"));
        mpv_host_dv_output_record record{};
        record.size = sizeof(record);
        record.abi_version = MPV_HOST_DV_OUTPUT_ABI_VERSION;
        if (!snapshot || snapshot(player, &record) < 0 ||
            record.size != sizeof(record) || record.abi_version != MPV_HOST_DV_OUTPUT_ABI_VERSION ||
            record.session_id != session || record.load_generation != epoch ||
            record.surface_generation != surface || !record.observation_epoch || !record.submit_serial)
            return result;
        // VO can invalidate its observation epoch between the two ABI reads
        // without changing the host fence. Do not mix two positive epochs.
        if (result.observationEpoch && result.observationEpoch != record.observation_epoch)
            return HardwareEvidence{"|hw1|unknown|0|0|0", revision};
        constexpr auto knownFlags = MPV_HOST_DV_RPU_APPLIED | MPV_HOST_DV_EL_ATTACHED |
            MPV_HOST_DV_FEL_APPLIED | MPV_HOST_DV_EL_RESIDUAL_INACTIVE;
        const auto flags = record.flags;
        const bool rpu = flags & MPV_HOST_DV_RPU_APPLIED;
        const bool attached = flags & MPV_HOST_DV_EL_ATTACHED;
        const bool fel = flags & MPV_HOST_DV_FEL_APPLIED;
        const bool inactive = flags & MPV_HOST_DV_EL_RESIDUAL_INACTIVE;
        if ((flags & ~knownFlags) || ((fel || inactive) && (!attached || !rpu)) ||
            (fel && inactive) || record.output_range > MPV_HOST_DV_RANGE_HLG)
            return result;
        if (revision != hwEvidenceFence_->load() || epoch != eventEpoch_.load() ||
            surface != generation_.load() || session != surfaceSessionHandle_.load() ||
            !hwObservationMediaActive_.load() || !positionActive_.load())
            return HardwareEvidence{"|hw1|unknown|0|0|0", revision};
        const char* output = record.output_range == MPV_HOST_DV_RANGE_HDR10 ? "HDR10" :
            record.output_range == MPV_HOST_DV_RANGE_HLG ? "HLG" :
            record.output_range == MPV_HOST_DV_RANGE_SDR ? "SDR" : "";
        // Profile/compatibility are not in the committed GPU frame ABI. Do not
        // infer either from source metadata or guess MEL from inactive residual.
        if (rpu || attached || fel || inactive || *output)
            result.wire = "|dv1|||" + std::string(rpu ? "1" : "") + "|" +
                (attached ? "1" : "") + "|" + (fel ? "FEL" : "") + "|" +
                (fel ? "1" : inactive ? "0" : "") + "|" + output + result.wire;
        return result;
    }

    void EventLoop(mpv_handle* player)
    {
        // dwidth_/dheight_/pause 相关本地变量只在事件线程读写，无需原子操作。
        int lastDispatchedWidth = 0;
        int lastDispatchedHeight = 0;
        int lastDispatchedPause = -1; // -1 表示尚未收到过第一次通知（用作基线，不上报）
        std::string lastDispatchedTracks;
        std::string lastDispatchedSubtitleText;
        std::string lastDispatchedHwdec;
        // 构建完整的 videoParams 消息：宽x高|hwdec|pixfmt|bitDepth|primaries|transfer|matrix|videoRange|fps|rotation|aspectRatio|interlaced|colorLevels|bitrate|renderBackend
        // renderBackend 为最后一个管道分隔字段（issue #77），反映**实际渲染路径**：
        // vulkan=vo_gpu_next 可 DV reshape；opengles=render API(vo_gpu)；software=render API 实际为 SW
        // （OpenGles 无法升级 GL 或硬解未请求时降级为 SW）。供 App 端做 DV 渲染能力提示。
        auto BuildVideoParamsMessage = [this, &lastDispatchedHwdec]() -> std::string {
            // pixelformat 在硬解时可能返回硬件名（如 "ohcodec"），此时用 hw-pixelformat
            // 作为 fallback（后者通常是标准格式如 "yuv420p"）。
            std::string displayPixfmt = vpPixfmt_;
            const bool isStdPixfmt = !displayPixfmt.empty() &&
                (displayPixfmt.find("yuv") == 0 || displayPixfmt.find("rgb") == 0 ||
                 displayPixfmt.find("nv") == 0 || displayPixfmt.find("p010") == 0 ||
                 displayPixfmt.find("gbrp") == 0 || displayPixfmt.find("gray") == 0 ||
                 displayPixfmt.find("ayuv") == 0 || displayPixfmt.find("ya8") == 0);
            if (!isStdPixfmt && !vpHwPixfmt_.empty()) {
                const bool isHwStd = vpHwPixfmt_.find("yuv") == 0 || vpHwPixfmt_.find("rgb") == 0 ||
                    vpHwPixfmt_.find("nv") == 0 || vpHwPixfmt_.find("p010") == 0 ||
                    vpHwPixfmt_.find("gbrp") == 0 || vpHwPixfmt_.find("gray") == 0;
                if (isHwStd) displayPixfmt = vpHwPixfmt_;
            }
            std::string msg = std::to_string(videoWidth_) + "x" + std::to_string(videoHeight_) + "|" + lastDispatchedHwdec;
            msg += "|" + displayPixfmt;
            msg += "|" + (vpBitDepth_ > 0 ? std::to_string(vpBitDepth_) : std::string());
            msg += "|" + vpPrimaries_;
            msg += "|" + vpTransfer_;
            msg += "|" + vpMatrix_;
            msg += "|" + vpVideoRange_;
            msg += "|" + (vpFps_ > 0 ? std::to_string(vpFps_) : std::string());
            msg += "|" + (vpRotate_ != 0 ? std::to_string(vpRotate_) : std::string("0"));
            msg += "|" + vpAspect_;
            msg += "|" + std::string(vpInterlaced_ ? "1" : "0");
            msg += "|" + vpColorLevels_;
            msg += "|" + (vpBitrate_ > 0 ? std::to_string(static_cast<int64_t>(vpBitrate_)) : std::string());
            // 实际渲染路径可能从 renderBackend_ 降级（OpenGles 无法升级 GL 时实际走 SW）。
            // 事件线程读取 isSwRenderer_（atomic）以上报真实路径，避免把 SW 误报为 opengles。
            std::string effectiveBackend = RenderBackendName(renderBackend_);
            if (renderBackend_ != vidall::render::RenderBackend::Vulkan && isSwRenderer_.load()) {
                effectiveBackend = "software";
            }
            msg += "|" + effectiveBackend;
            return msg;
        };
        std::string lastHardwareWire;
        std::uint64_t lastHardwareRevision = 0;
        auto DispatchVideoParams = [this, player, &BuildVideoParamsMessage, &lastHardwareWire, &lastHardwareRevision]() {
            const auto evidence = ReadPlaybackEvidence(player);
            lastHardwareWire = evidence.wire;
            lastHardwareRevision = evidence.revision;
            Dispatch("videoParams", BuildVideoParamsMessage() + evidence.wire, evidence.revision);
        };
        // 构建完整的 audioParams 消息：samplerate|channels|channelCount|format
        auto BuildAudioParamsMessage = [this]() -> std::string {
            std::string msg = std::to_string(apSamplerate_);
            msg += "|" + apChannels_;
            msg += "|" + std::to_string(apChannelCount_);
            msg += "|" + apFormat_;
            msg += "|" + (apBitrate_ > 0 ? std::to_string(static_cast<int64_t>(apBitrate_)) : std::string());
            return msg;
        };
        // 把当前缓存的 time-pos/duration（秒）转成毫秒并以 JSON 字符串派发给 ArkTS。
        // 仅当至少有一个有效值且与上次派发值不同时才发，避免 mpv 同值重复触发造成洪泛。
        // ArkTS 侧再叠加 100ms 节流（见 playerSession.ets 的 position 分支）。
        // time-pos < 0（mpv 初始化/无媒体）或 duration <= 0（直播/未知时长）按 0 上报，
        // 让消费方知道"位置未知"而非收到陈旧的旧值。
        auto DispatchPositionIfChanged = [this]() -> void {
            // 旧文件残留的 time-pos 在新文件 FILE_LOADED 之前不派发，避免携带新
            // eventEpoch_ 把旧媒体进度误报给 ArkTS（Load() 已置 positionActive_=false）。
            if (!positionActive_) return;
            const long long posMs = positionSeconds_ > 0 ? static_cast<long long>(positionSeconds_ * 1000.0 + 0.5) : 0;
            const long long durMs = durationSeconds_ > 0 ? static_cast<long long>(durationSeconds_ * 1000.0 + 0.5) : 0;
            if (positionSeconds_ < 0 && durationSeconds_ < 0) return;
            if (posMs == lastPositionMs_ && durMs == lastDurationMs_) return;
            lastPositionMs_ = posMs;
            lastDurationMs_ = durMs;
            std::string msg = "{\"positionMs\":";
            msg += std::to_string(posMs);
            msg += ",\"durationMs\":";
            msg += std::to_string(durMs);
            msg += "}";
            Dispatch("position", msg);
        };
        int64_t activeEntry = -1;
        int64_t loadedEntry = -1;
        auto nextHardwarePoll = std::chrono::steady_clock::time_point{};
        while (!stopEvents_) {
            mpv_event* event = mpv_wait_event(player, 0.1);
            if (event->event_id == MPV_EVENT_SHUTDOWN) break;
            if (isolation_ && event->event_id == MPV_EVENT_CLIENT_MESSAGE && event->data) {
                auto* msg = static_cast<mpv_event_client_message*>(event->data);
                if ((msg->num_args == 3 || msg->num_args == 5) &&
                    !std::strcmp(msg->args[0], "vidall-ohcodec-quarantined")) {
                    const auto fault = vidall::runtime::ParseQuarantineFault(msg->num_args, msg->args);
                    // 独立记录先于实例回调；关闭中的旧会话也不能丢掉故障事实。
                    vidall::runtime::RecordSessionFault(fault.platformError, fault.stage, fault.sessionId, fault.loadGeneration);
                    isolation_->Quarantine();
                    hwObservationMediaActive_ = false;
                    hwEvidenceFence_->fetch_add(2);
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "OHCodec isolated session=%{public}llu stage=%{public}s platform_error=%{public}s",
                        static_cast<unsigned long long>(surfaceSessionHandle_), msg->args[1], msg->args[2]);
                    Dispatch("error", "OHCodec playback session unavailable");
                    break;
                }
            }
            if (event->event_id == MPV_EVENT_START_FILE && event->data) {
                activeEntry = static_cast<const mpv_event_start_file*>(event->data)->playlist_entry_id;
                loadedEntry = -1;
                RefreshHardwareObservation(loadedEntry);
            }
            if (event->event_id == MPV_EVENT_COMMAND_REPLY) {
                CompletionReply(*event);
                RefreshHardwareObservation(loadedEntry);
            }
            // VIDEO_RECONFIG只表明输出格式已更新，Vulkan首帧/音频可能还在初始化。
            // 首次重启完成后再通知playing；seek/尺寸更新不重复，非Vulkan路径由渲染循环通知。
            if (renderBackend_ == vidall::render::RenderBackend::Vulkan &&
                event->event_id == MPV_EVENT_PLAYBACK_RESTART) {
                if (!firstFrameSent_.exchange(true)) {
                    Dispatch("state", "playing");
                }
            }
            // 诊断（issue #71）：转发 mpv 日志消息到 hilog，便于真机定位 vo_gpu_next/ohosvk/Vulkan 初始化。
            if (event->event_id == MPV_EVENT_LOG_MESSAGE) {
                const auto* log = static_cast<mpv_event_log_message*>(event->data);
                if (log != nullptr && log->text != nullptr) {
                    OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                        "mpv[%{public}s]: %{public}s", log->prefix != nullptr ? log->prefix : "", log->text);
                }
            }
            if (event->event_id == MPV_EVENT_END_FILE) {
                const auto* end = static_cast<mpv_event_end_file*>(event->data);
                CompleteFile(end);
                if (end && end->playlist_entry_id == loadedEntry) loadedEntry = -1;
                RefreshHardwareObservation(loadedEntry);
                if (!end || end->playlist_entry_id != activeEntry) continue;
                activeEntry = -1;
                // 重置 video-params 缓存，避免跨文件残留旧属性
                vpPixfmt_.clear(); vpHwPixfmt_.clear(); vpBitDepth_ = 0; vpPrimaries_.clear();
                vpTransfer_.clear(); vpMatrix_.clear(); vpVideoRange_.clear();
                vpFps_ = 0; vpRotate_ = 0; vpAspect_.clear(); vpInterlaced_ = false;
                vpColorLevels_.clear();
                vpBitrate_ = 0;
                // 重置 audio-params 缓存
                apSamplerate_ = 0; apChannels_.clear(); apChannelCount_ = 0; apFormat_.clear();
                apBitrate_ = 0;
                // 重置 position 缓存，避免跨文件残留旧进度；下次新文件的 time-pos/duration
                // 属性变化会重新填充并触发派发。
                positionSeconds_ = -1.0;
                durationSeconds_ = -1.0;
                lastPositionMs_ = -1;
                lastDurationMs_ = -1;
                // 抑制旧文件残留 time-pos：END_FILE 后到新文件 FILE_LOADED 之间不派发 position。
                positionActive_ = false;
            }
            if (event->event_id == MPV_EVENT_FILE_LOADED) {
                // 新文件已加载就绪，激活 position 派发。在此之前 Load() 已把
                // positionActive_ 置 false，旧文件残留的 time-pos 会被丢弃，
                // 不会携带新 eventEpoch_ 误报旧媒体进度。
                positionActive_ = true;
                loadedEntry = activeEntry;
                RefreshHardwareObservation(loadedEntry);
            }
            if (event->event_id == MPV_EVENT_PROPERTY_CHANGE) {
                const auto* prop = static_cast<mpv_event_property*>(event->data);
                if (prop != nullptr && prop->format == MPV_FORMAT_STRING && prop->data != nullptr &&
                    std::strcmp(prop->name, "hwdec-current") == 0) {
                    const char* hwdecCurrent = *static_cast<char**>(prop->data);
                    const std::string hwdec = (hwdecCurrent != nullptr) ? hwdecCurrent : "";
                    OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG, "hwdec-current: %{public}s", hwdec.c_str());
                    if (hwdec != lastDispatchedHwdec) {
                        lastDispatchedHwdec = hwdec;
                        const int width = videoWidth_;
                        const int height = videoHeight_;
                        if (width > 0 && height > 0) {
                            DispatchVideoParams();
                        }
                    }
                }
                if (prop != nullptr && prop->format == MPV_FORMAT_INT64 && prop->data != nullptr) {
                    const int64_t value = *static_cast<int64_t*>(prop->data);
                    if (std::strcmp(prop->name, "dwidth") == 0) videoWidth_ = static_cast<int>(value);
                    if (std::strcmp(prop->name, "dheight") == 0) videoHeight_ = static_cast<int>(value);
                    const int width = videoWidth_;
                    const int height = videoHeight_;
                    if (width > 0 && height > 0 && (width != lastDispatchedWidth || height != lastDispatchedHeight)) {
                        lastDispatchedWidth = width;
                        lastDispatchedHeight = height;
                        // 附带当前已知的 hwdec 状态和 video-params 扩展字段。
                        DispatchVideoParams();
                    }
                }
                if (prop != nullptr && prop->format == MPV_FORMAT_FLAG && prop->data != nullptr &&
                    std::strcmp(prop->name, "pause") == 0) {
                    const int value = *static_cast<int*>(prop->data);
                    if (lastDispatchedPause == -1) {
                        // 首次通知只作为基线记录，避免在尚未真正暂停/恢复过时误报状态。
                        lastDispatchedPause = value;
                    } else if (value != lastDispatchedPause) {
                        lastDispatchedPause = value;
                        Dispatch("state", value ? "paused" : "resumed");
                    }
                }
                // container-fps 属性变化：更新缓存并触发 videoParams 重新上报
                if (prop != nullptr && prop->format == MPV_FORMAT_DOUBLE && prop->data != nullptr &&
                    std::strcmp(prop->name, "container-fps") == 0) {
                    const double fps = *static_cast<double*>(prop->data);
                    if (vpFps_ != fps && fps > 0) {
                        vpFps_ = fps;
                        if (videoWidth_ > 0 && videoHeight_ > 0) {
                            DispatchVideoParams();
                        }
                    }
                }
                if (prop != nullptr && prop->format == MPV_FORMAT_NODE && prop->data != nullptr &&
                    std::strcmp(prop->name, "track-list") == 0) {
                    const std::string encoded = EncodeTrackList(static_cast<mpv_node*>(prop->data));
                    if (encoded != lastDispatchedTracks) {
                        lastDispatchedTracks = encoded;
                        Dispatch("tracks", encoded);
                    }
                }
                // video-params 属性变化：更新扩展字段缓存并重新 Dispatch videoParams
                if (prop != nullptr && prop->format == MPV_FORMAT_NODE && prop->data != nullptr &&
                    std::strcmp(prop->name, "video-params") == 0) {
                    const mpv_node* vpNode = static_cast<mpv_node*>(prop->data);
                    if (vpNode != nullptr && vpNode->format == MPV_FORMAT_NODE_MAP && vpNode->u.list != nullptr) {
                        const mpv_node_list* map = vpNode->u.list;
                        bool changed = false;
                        for (int j = 0; j < map->num; ++j) {
                            if (map->keys[j] == nullptr) continue;
                            const std::string key = map->keys[j];
                            const mpv_node& val = map->values[j];
                            // mpv video-params 节点键名：pixelformat（不是 pixfmt）、
                            // aspect（DOUBLE 不是 STRING）、无 bits-per-component。
                            // 位深度从 pixelformat 字符串尾部数字推断（如 yuv420p10→10）。
                            if (key == "pixelformat" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                const std::string pf = val.u.string;
                                if (vpPixfmt_ != pf) {
                                    vpPixfmt_ = pf;
                                    // 从像素格式字符串推断位深度：yuv420p→8, yuv420p10→10, yuv420p12→12
                                    int bd = 8;
                                    auto pos = pf.find_last_not_of("0123456789");
                                    if (pos != std::string::npos && pos + 1 < pf.length()) {
                                        const std::string numPart = pf.substr(pos + 1);
                                        const int parsed = std::atoi(numPart.c_str());
                                        if (parsed > 0) bd = parsed;
                                    }
                                    if (vpBitDepth_ != bd) { vpBitDepth_ = bd; }
                                    changed = true;
                                }
                            } else if (key == "hw-pixelformat" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                // hw-pixelformat 是硬件解码器输出的像素格式，当 pixelformat
                                // 为硬件名（如 "ohcodec"）时作为 fallback。
                                const std::string hwpf = val.u.string;
                                if (vpHwPixfmt_ != hwpf) { vpHwPixfmt_ = hwpf; changed = true; }
                            } else if (key == "primaries" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                if (vpPrimaries_ != val.u.string) { vpPrimaries_ = val.u.string; changed = true; }
                            } else if (key == "gamma" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                // mpv video-params 节点用 "gamma" 表示传输函数（transfer function），
                                // 不是 "transfer"。旧代码用 "transfer" 导致始终读不到值。
                                if (vpTransfer_ != val.u.string) { vpTransfer_ = val.u.string; changed = true; }
                            } else if (key == "colormatrix" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                // mpv video-params 节点用 "colormatrix"，不是 "matrix"。
                                if (vpMatrix_ != val.u.string) { vpMatrix_ = val.u.string; changed = true; }
                            } else if (key == "colorlevels" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                if (vpColorLevels_ != val.u.string) { vpColorLevels_ = val.u.string; changed = true; }
                            } else if (key == "sig-peak" && val.format == MPV_FORMAT_DOUBLE) {
                                // 从 sig-peak 推断视频范围：>1.0→HDR，≈1.0→SDR
                                const std::string range = val.u.double_ > 1.01 ? "HDR" : "SDR";
                                if (vpVideoRange_ != range) { vpVideoRange_ = range; changed = true; }
                            } else if (key == "rotate" && val.format == MPV_FORMAT_INT64) {
                                const int rot = static_cast<int>(val.u.int64);
                                if (vpRotate_ != rot) { vpRotate_ = rot; changed = true; }
                            } else if (key == "aspect" && val.format == MPV_FORMAT_DOUBLE) {
                                // mpv video-params 的 aspect 是 DOUBLE（如 1.777778），不是 STRING。
                                // 格式化为简短字符串（保留 3 位小数）。
                                char buf[32];
                                snprintf(buf, sizeof(buf), "%.3f", val.u.double_);
                                const std::string aspectStr(buf);
                                if (vpAspect_ != aspectStr) { vpAspect_ = aspectStr; changed = true; }
                            } else if (key == "interlaced" && val.format == MPV_FORMAT_FLAG) {
                                const bool il = val.u.flag != 0;
                                if (vpInterlaced_ != il) { vpInterlaced_ = il; changed = true; }
                            }
                        }
                        // 诊断：全量 dump mpv video-params。其中 colormatrix 即色彩系统
                        // (repr.sys)：Dolby Vision 未被剥离时应为 "dolbyvision"；被 vo_gpu 的
                        // restore_dovi_mapping 剥离后为基础系统（如 bt2020nc）。结合 primaries/
                        // gamma/max-luma/light 可定位 DV Profile 5 是否被应用。仅日志，不改逻辑。
                        std::string diag;
                        diag.reserve(256);
                        for (int j = 0; j < map->num; ++j) {
                            if (map->keys[j] == nullptr) continue;
                            diag += map->keys[j];
                            diag += "=";
                            const mpv_node& v = map->values[j];
                            if (v.format == MPV_FORMAT_STRING && v.u.string) {
                                diag += v.u.string;
                            } else if (v.format == MPV_FORMAT_INT64) {
                                diag += std::to_string(v.u.int64);
                            } else if (v.format == MPV_FORMAT_DOUBLE) {
                                char db[32]; snprintf(db, sizeof(db), "%.3f", v.u.double_); diag += db;
                            } else if (v.format == MPV_FORMAT_FLAG) {
                                diag += v.u.flag ? "1" : "0";
                            } else {
                                continue;
                            }
                            diag += " ";
                        }
                        OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                            "video-params diag: %{public}s", diag.c_str());
                        if (changed && videoWidth_ > 0 && videoHeight_ > 0) {
                            DispatchVideoParams();
                        }
                    }
                }
                // audio-params 属性变化：更新音频参数缓存并 Dispatch audioParams
                if (prop != nullptr && prop->format == MPV_FORMAT_NODE && prop->data != nullptr &&
                    std::strcmp(prop->name, "audio-params") == 0) {
                    const mpv_node* apNode = static_cast<mpv_node*>(prop->data);
                    if (apNode != nullptr && apNode->format == MPV_FORMAT_NODE_MAP && apNode->u.list != nullptr) {
                        const mpv_node_list* map = apNode->u.list;
                        bool changed = false;
                        for (int j = 0; j < map->num; ++j) {
                            if (map->keys[j] == nullptr) continue;
                            const std::string key = map->keys[j];
                            const mpv_node& val = map->values[j];
                            if (key == "samplerate" && val.format == MPV_FORMAT_INT64) {
                                const int sr = static_cast<int>(val.u.int64);
                                if (apSamplerate_ != sr) { apSamplerate_ = sr; changed = true; }
                            } else if (key == "channels" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                if (apChannels_ != val.u.string) { apChannels_ = val.u.string; changed = true; }
                            } else if (key == "channel-count" && val.format == MPV_FORMAT_INT64) {
                                const int cc = static_cast<int>(val.u.int64);
                                if (apChannelCount_ != cc) { apChannelCount_ = cc; changed = true; }
                            } else if (key == "format" && val.format == MPV_FORMAT_STRING && val.u.string != nullptr) {
                                if (apFormat_ != val.u.string) { apFormat_ = val.u.string; changed = true; }
                            }
                        }
                        if (changed) {
                            Dispatch("audioParams", BuildAudioParamsMessage());
                        }
                    }
                }
                // video-bitrate 属性变化：实时视频解码码率（bps），追加到 videoParams 消息。
                // 码率波动频繁，仅在变化超过 5% 时才 dispatch，避免 UI 刷屏。
                if (prop != nullptr && prop->format == MPV_FORMAT_DOUBLE && prop->data != nullptr &&
                    std::strcmp(prop->name, "video-bitrate") == 0) {
                    const double br = *static_cast<double*>(prop->data);
                    if (br > 0 && videoWidth_ > 0 && videoHeight_ > 0) {
                        const double threshold = vpBitrate_ > 0 ? vpBitrate_ * 0.05 : 1.0;
                        if (std::abs(br - vpBitrate_) > threshold) {
                            vpBitrate_ = br;
                            DispatchVideoParams();
                        }
                    }
                }
                // audio-bitrate 属性变化：实时音频解码码率（bps），追加到 audioParams 消息。
                if (prop != nullptr && prop->format == MPV_FORMAT_DOUBLE && prop->data != nullptr &&
                    std::strcmp(prop->name, "audio-bitrate") == 0) {
                    const double br = *static_cast<double*>(prop->data);
                    if (br > 0) {
                        const double threshold = apBitrate_ > 0 ? apBitrate_ * 0.05 : 1.0;
                        if (std::abs(br - apBitrate_) > threshold) {
                            apBitrate_ = br;
                            Dispatch("audioParams", BuildAudioParamsMessage());
                        }
                    }
                }
                if (prop != nullptr && prop->format == MPV_FORMAT_DOUBLE && prop->data != nullptr &&
                    (std::strcmp(prop->name, "time-pos") == 0 || std::strcmp(prop->name, "duration") == 0)) {
                    // mpv time-pos/duration 均为秒（double）。time-pos 在文件加载初期可能
                    // 为负或缺失（属性不存在）；duration 在直播/未知时长时为 0 或负。这里只更新
                    // 对应缓存，再交给 DispatchPositionIfChanged 决定是否派发，避免同值洪泛。
                    const double seconds = *static_cast<double*>(prop->data);
                    if (std::strcmp(prop->name, "time-pos") == 0) {
                        positionSeconds_ = seconds;
                    } else {
                        durationSeconds_ = seconds;
                    }
                    DispatchPositionIfChanged();
                }
                if (prop != nullptr && std::strcmp(prop->name, "sub-text") == 0) {
                    // MPV_FORMAT_STRING 属性变化事件里 prop->data 是 char**；无字幕命中时
                    // mpv 上报空字符串（而非属性不存在），据此可以上报"当前无字幕"。
                    const std::string text = (prop->format == MPV_FORMAT_STRING && prop->data != nullptr)
                        ? std::string(*static_cast<char**>(prop->data)) : std::string();
                    if (text != lastDispatchedSubtitleText) {
                        lastDispatchedSubtitleText = text;
                        Dispatch("subtitleText", text);
                    }
                }
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextHardwarePoll) {
                nextHardwarePoll = now + std::chrono::milliseconds(100);
                const auto evidence = ReadPlaybackEvidence(player);
                if ((evidence.wire != lastHardwareWire || evidence.revision != lastHardwareRevision) &&
                    videoWidth_ > 0 && videoHeight_ > 0)
                    DispatchVideoParams();
            }
        }
    }


    void RenderLoop()
    {
        std::uint64_t id = 0;
        try { id = std::stoull(surfaceId_); } catch (...) { MarkRendererFailed(); return; }
        OHNativeWindow* window = nullptr;
        int createRc = OH_NativeWindow_CreateNativeWindowFromSurfaceId(id, &window);
        if (createRc != 0 || window == nullptr) {
            OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "CreateNativeWindowFromSurfaceId failed rc=%{public}d window=%{public}d", createRc, window != nullptr);
            MarkRendererFailed(); return;
        }
        window_ = window;

        if (renderBackend_ == vidall::render::RenderBackend::Vulkan) {
            int64_t wid = static_cast<int64_t>(id);
            int widRc = mpv_set_property(player_.get(), "wid", MPV_FORMAT_INT64, &wid);
            OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                "vo_gpu_next(ohosvk) window bind: wid=%{public}lld rc=%{public}d",
                static_cast<long long>(wid), widRc);
            // 再次绑定时覆盖上一个 Surface 留下的属性，不能沿用上一代宽高。
            int width = width_.load(), height = height_.load();
            int geometryRc = widRc < 0 ? -1 : OH_NativeWindow_NativeWindowHandleOpt(
                window_, SET_BUFFER_GEOMETRY, width, height);
            std::string size = std::to_string(width) + "x" + std::to_string(height);
            int sizeRc = geometryRc != 0 ? -1 : mpv_set_property_string(
                player_.get(), "ohos-surface-size", size.c_str());
            OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                "SurfaceResize session=%{public}llu generation=%{public}llu backend=vulkan bind=%{public}dx%{public}d geometryRc=%{public}d propertyRc=%{public}d actual=unavailable",
                static_cast<unsigned long long>(surfaceSessionHandle_), static_cast<unsigned long long>(generation_), width, height, geometryRc, sizeRc);
            {
                std::lock_guard<std::mutex> lock(rendererMutex_);
                rendererReady_ = widRc == 0 && geometryRc == 0 && sizeRc >= 0;
                rendererFailed_ = !rendererReady_;
                rendererReadyCv_.notify_one();
            }
            return;
        }

        // 安全降级策略：先创建 SW render context，再在 GLES 能力已确认时升级。
        // 此分支不会设置 Vulkan 选项，也不会进入 pl_vulkan_create。
        // standard 路径先创建 SW context，再按预初始化策略决定是否升级 GL。
        // GL 在模拟器上可能 SIGSEGV，需要安全检测。
        // 第一步：创建 SW context；失败时明确上报，不保证所有媒体均可播放。
        {
            const char* swApi = MPV_RENDER_API_TYPE_SW;
            mpv_render_param swParams[] = {
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(swApi)},
                {MPV_RENDER_PARAM_INVALID, nullptr}
            };
            int swRc = mpv_render_context_create(&renderer_, player_.get(), swParams);
            if (swRc < 0) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "mpv_render_context_create(SW) failed rc=%{public}d", swRc);
                MarkRendererFailed("RENDER_BACKEND_UNAVAILABLE"); return;
            }
        }
        isSwRenderer_.store(true);
        OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG, "SW renderer created as baseline");

        // 第二步：仅在预初始化能力策略已确认 GLES 可用时尝试升级。
        if (hardwareDecodingRequested_.load() &&
            renderBackend_ == vidall::render::RenderBackend::OpenGles) {
            if (TryUpgradeToGlRenderer()) {
                OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG, "Upgraded to GL renderer");
                GlRenderLoop();
                return;
            }
        }

        // SW render loop（恢复 63222bd0 的可靠实现）
        SwRenderLoop();
    }

    // 检测 GL 可用性并升级渲染 context：SW → GL
    // 前提：已确认 libEGL_impl.so 存在（调用方已检查），此函数不再使用 fork。
    bool TryUpgradeToGlRenderer()
    {
        // 先释放已有的 SW renderer
        if (renderer_ != nullptr) {
            mpv_render_context_set_update_callback(renderer_, nullptr, nullptr);
            mpv_render_context_free(renderer_);
            renderer_ = nullptr;
        }

        // 直接在主进程中创建 GL context（调用方已确认 GL impl 存在）
        eglDisplay_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (eglDisplay_ == EGL_NO_DISPLAY) return false;
        EGLint major = 0, minor = 0;
        if (!eglInitialize(eglDisplay_, &major, &minor)) { eglDisplay_ = EGL_NO_DISPLAY; return false; }
        EGLint configAttribs[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };
        EGLint numConfigs = 0;
        if (!eglChooseConfig(eglDisplay_, configAttribs, &eglConfig_, 1, &numConfigs) || numConfigs < 1) { eglTerminate(eglDisplay_); eglDisplay_ = EGL_NO_DISPLAY; return false; }
        EGLint contextAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
        eglContext_ = eglCreateContext(eglDisplay_, eglConfig_, EGL_NO_CONTEXT, contextAttribs);
        if (eglContext_ == EGL_NO_CONTEXT) { eglTerminate(eglDisplay_); eglDisplay_ = EGL_NO_DISPLAY; return false; }
        eglSurface_ = eglCreateWindowSurface(eglDisplay_, eglConfig_, reinterpret_cast<EGLNativeWindowType>(window_), nullptr);
        if (eglSurface_ == EGL_NO_SURFACE) { eglDestroyContext(eglDisplay_, eglContext_); eglContext_ = EGL_NO_CONTEXT; eglTerminate(eglDisplay_); eglDisplay_ = EGL_NO_DISPLAY; return false; }
        if (!eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_)) { eglDestroySurface(eglDisplay_, eglSurface_); eglSurface_ = EGL_NO_SURFACE; eglDestroyContext(eglDisplay_, eglContext_); eglContext_ = EGL_NO_CONTEXT; eglTerminate(eglDisplay_); eglDisplay_ = EGL_NO_DISPLAY; return false; }
        mpv_opengl_init_params glInit{ &MpvGlGetProcAddress, nullptr };
        const char* api = MPV_RENDER_API_TYPE_OPENGL;
        // 诊断：确认渲染后端。render API 只有 OPENGL/SW 两种，OPENGL=vo_gpu，无 gpu-next。
        // Dolby Vision Profile 5 的 dovi RPU→显示 reshape 需 vo_gpu_next，本 render API 不可达。
        OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
            "render context api=%{public}s vo=libmpv(vo_gpu): DV dovi reshape 需 vo_gpu_next（render API 不可达）",
            api);
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(api)},
            {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
            {MPV_RENDER_PARAM_INVALID, nullptr}
        };
        int rc = mpv_render_context_create(&renderer_, player_.get(), params);
        if (rc < 0) {
            OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "GL context create failed rc=%{public}d after child confirmed safe", rc);
            eglMakeCurrent(eglDisplay_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(eglDisplay_, eglSurface_); eglSurface_ = EGL_NO_SURFACE;
            eglDestroyContext(eglDisplay_, eglContext_); eglContext_ = EGL_NO_CONTEXT;
            eglTerminate(eglDisplay_); eglDisplay_ = EGL_NO_DISPLAY;
            return false;
        }
        isSwRenderer_.store(false);
        return true;
    }

    void GlRenderLoop()
    {
        mpv_render_context_set_update_callback(renderer_, NotifyRender, this);
        { std::lock_guard<std::mutex> lock(rendererMutex_); rendererReady_ = true; rendererReadyCv_.notify_one(); }
        int lastBufferWidth = 0;
        int lastBufferHeight = 0;

        while (true) {
            bool geometryDirty = false;
            int width = 0, height = 0;
            {
                std::unique_lock<std::mutex> lock(rendererMutex_);
                renderCondition_.wait_for(lock, std::chrono::milliseconds(16), [this] { return stopRenderer_ || renderRequested_ || geometryDirty_; });
                if (stopRenderer_) break;
                renderRequested_ = false;
                geometryDirty = geometryDirty_.exchange(false);
                width = width_;
                height = height_;
            }
            if (width <= 0 || height <= 0) continue;
            if (geometryDirty) {
                // 更换窗口时仍保持原 GL context 当前，失败路径也能安全释放 libmpv。
                if (!eglMakeCurrent(eglDisplay_, EGL_NO_SURFACE, EGL_NO_SURFACE, eglContext_)) {
                    const EGLint attributes[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
                    EGLSurface parking = eglCreatePbufferSurface(eglDisplay_, eglConfig_, attributes);
                    bool parked = parking != EGL_NO_SURFACE &&
                        eglMakeCurrent(eglDisplay_, parking, parking, eglContext_);
                    // EGL 会在当前表面解除绑定后完成销毁。
                    if (parking != EGL_NO_SURFACE) eglDestroySurface(eglDisplay_, parking);
                    if (!parked) {
                        MarkRendererFailed();
                        Dispatch("error", "MPV display context resize failed");
                        break;
                    }
                }
                if (!eglDestroySurface(eglDisplay_, eglSurface_)) {
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "MpvBuffer resize detach failed egl=%{public}d", eglGetError());
                    MarkRendererFailed();
                    Dispatch("error", "MPV display surface resize failed");
                    break;
                }
                eglSurface_ = EGL_NO_SURFACE;
                int geometryRc = OH_NativeWindow_NativeWindowHandleOpt(window_, SET_BUFFER_GEOMETRY, width, height);
                if (geometryRc != 0) {
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "MpvBuffer geometry failed rc=%{public}d", geometryRc);
                    MarkRendererFailed();
                    Dispatch("error", "MPV display buffer resize failed");
                    break;
                }
                eglSurface_ = eglCreateWindowSurface(eglDisplay_, eglConfig_, reinterpret_cast<EGLNativeWindowType>(window_), nullptr);
                if (eglSurface_ == EGL_NO_SURFACE ||
                    !eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_)) {
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "MpvBuffer resize bind failed egl=%{public}d", eglGetError());
                    MarkRendererFailed();
                    Dispatch("error", "MPV display surface creation failed");
                    break;
                }
            }
            uint64_t updateFlags = mpv_render_context_update(renderer_);
            // 暂停时也重绘最后一帧；尺寸变更不能依赖新的解码帧到达。
            if (!geometryDirty && (updateFlags & MPV_RENDER_UPDATE_FRAME) == 0) continue;
            EGLint bufferWidth = 0;
            EGLint bufferHeight = 0;
            if (!eglQuerySurface(eglDisplay_, eglSurface_, EGL_WIDTH, &bufferWidth) ||
                !eglQuerySurface(eglDisplay_, eglSurface_, EGL_HEIGHT, &bufferHeight) ||
                bufferWidth <= 0 || bufferHeight <= 0) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "MpvBuffer query failed egl=%{public}d", eglGetError());
                MarkRendererFailed();
                Dispatch("error", "MPV display buffer query failed");
                break;
            }
            if (geometryDirty || bufferWidth != lastBufferWidth || bufferHeight != lastBufferHeight) {
                OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                    "SurfaceResize session=%{public}llu generation=%{public}llu backend=gl requested=%{public}dx%{public}d actual=%{public}dx%{public}d redraw=%{public}d",
                    static_cast<unsigned long long>(surfaceSessionHandle_), static_cast<unsigned long long>(generation_), width, height, bufferWidth, bufferHeight, geometryDirty);
                lastBufferWidth = bufferWidth;
                lastBufferHeight = bufferHeight;
            }
            // libmpv 要求 FBO 尺寸是实际 framebuffer 尺寸，不能用 ArkUI 布局的期望值代替。
            mpv_opengl_fbo fbo{ 0, bufferWidth, bufferHeight, 0 };
            int flipY = 1;
            mpv_render_param frame[] = {
                {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
                {MPV_RENDER_PARAM_FLIP_Y, &flipY},
                {MPV_RENDER_PARAM_INVALID, nullptr}
            };
            int renderResult = mpv_render_context_render(renderer_, frame);
            if (renderResult < 0) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "mpv_render_context_render failed rc=%{public}d", renderResult);
                continue;
            }
            if (!eglSwapBuffers(eglDisplay_, eglSurface_)) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "MpvBuffer swap failed egl=%{public}d", eglGetError());
                MarkRendererFailed();
                Dispatch("error", "MPV display buffer presentation failed");
                break;
            }
            if (!firstFrameSent_.exchange(true)) {
                Dispatch("state", "playing");
            }
        }
        DestroyRenderer();
    }

    // SW 渲染循环：基于 63222bd0 的可靠实现，增加 PixelMap fallback
    // 优先 NativeWindow（SET_FORMAT/SET_USAGE/mmap 回退），连续失败时降级 PixelMap
    void SwRenderLoop()
    {
        OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG, "Entering SW render loop");
        // mpv 软件渲染输出 RGBA8888（每像素 4 字节），Surface 缓冲区格式必须匹配，
        // 否则显示 HDI 层会拒绝分配缓冲区（"format X can not support"）。
        int32_t format = NATIVEBUFFER_PIXEL_FMT_RGBA_8888;
        OH_NativeWindow_NativeWindowHandleOpt(window_, SET_FORMAT, format);
        OH_NativeWindow_NativeWindowHandleOpt(window_, SET_BUFFER_GEOMETRY, width_.load(), height_.load());
        // 软件渲染需要 CPU 直接写入缓冲区，必须显式声明 CPU 读写 usage，
        // 否则分配到的 BufferHandle::virAddr 为空（仅 GPU 可访问），导致每帧都被丢弃。
        uint64_t usage = NATIVEBUFFER_USAGE_CPU_READ | NATIVEBUFFER_USAGE_CPU_WRITE;
        OH_NativeWindow_NativeWindowHandleOpt(window_, SET_USAGE, usage);

        mpv_render_context_set_update_callback(renderer_, NotifyRender, this);
        { std::lock_guard<std::mutex> lock(rendererMutex_); rendererReady_ = true; rendererReadyCv_.notify_one(); }

        std::vector<uint8_t> pixels;
        bool useNativeWindow = true;
        int nativeWindowFailCount = 0;
        constexpr int MAX_NATIVE_WINDOW_FAILS = 30;

        bool redrawPending = false;
        unsigned int consecutiveFlushFailures = 0;
        while (true) {
            bool geometryDirty = false;
            int width = 0, height = 0;
            {
                std::unique_lock<std::mutex> lock(rendererMutex_);
                renderCondition_.wait_for(lock, std::chrono::milliseconds(16), [this] { return stopRenderer_ || renderRequested_ || geometryDirty_; });
                if (stopRenderer_) break;
                renderRequested_ = false;
                geometryDirty = geometryDirty_.exchange(false);
                width = width_;
                height = height_;
            }
            if (geometryDirty && useNativeWindow) {
                int rc = OH_NativeWindow_NativeWindowHandleOpt(window_, SET_BUFFER_GEOMETRY, width, height);
                OH_LOG_Print(LOG_APP, rc == 0 ? LOG_INFO : LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                    "SurfaceResize session=%{public}llu generation=%{public}llu backend=sw requested=%{public}dx%{public}d geometryRc=%{public}d",
                    static_cast<unsigned long long>(surfaceSessionHandle_), static_cast<unsigned long long>(generation_), width, height, rc);
                if (rc != 0) {
                    MarkRendererFailed();
                    Dispatch("error", "MPV display buffer resize failed");
                    break;
                }
            }
            uint64_t updateFlags = mpv_render_context_update(renderer_);
            redrawPending = redrawPending || geometryDirty;
            if (!redrawPending && (updateFlags & MPV_RENDER_UPDATE_FRAME) == 0) continue;
            if (width <= 0 || height <= 0) continue;
            size_t stride = static_cast<size_t>(width) * 4;
            pixels.resize(stride * static_cast<size_t>(height));
            int size[] = {width, height}; char* rgba = const_cast<char*>("rgba");
            mpv_render_param frame[] = {{MPV_RENDER_PARAM_SW_SIZE, size}, {MPV_RENDER_PARAM_SW_FORMAT, rgba}, {MPV_RENDER_PARAM_SW_STRIDE, &stride}, {MPV_RENDER_PARAM_SW_POINTER, pixels.data()}, {MPV_RENDER_PARAM_INVALID, nullptr}};
            int renderResult = mpv_render_context_render(renderer_, frame);
            if (renderResult < 0) {
                OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "mpv_render_context_render failed rc=%{public}d", renderResult);
                continue;
            }

            if (useNativeWindow) {
                // NativeWindow 直接写入路径（高优先级，大部分设备可用）
                OHNativeWindowBuffer* buffer = nullptr;
                int fence = -1;
                int requestRc = OH_NativeWindow_NativeWindowRequestBuffer(window_, &buffer, &fence);
                if (requestRc != 0 || buffer == nullptr) {
                    if (fence >= 0) close(fence);
                    nativeWindowFailCount++;
                    if (nativeWindowFailCount >= MAX_NATIVE_WINDOW_FAILS) {
                        OH_LOG_Print(LOG_APP, LOG_WARN, LOG_DOMAIN, LOG_TAG, "NativeWindow failed %d times, switching to PixelMap fallback", nativeWindowFailCount);
                        useNativeWindow = false;
                    }
                    continue;
                }
                nativeWindowFailCount = 0;
                if (!vidall::render::WaitAndCloseReleaseFence(fence)) {
                    // 未确认可写时不取 handle、不映射、不写入，只归还生产者申请。
                    int abortRc = OH_NativeWindow_NativeWindowAbortBuffer(window_, buffer);
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "MpvBuffer release fence failed abortRc=%{public}d", abortRc);
                    MarkRendererFailed();
                    Dispatch("error", "MPV display buffer fence failed");
                    break;
                }
                BufferHandle* target = OH_NativeWindow_GetBufferHandleFromNative(buffer);
                void* mappedAddr = nullptr;
                bool ownsMapping = false;
                if (target != nullptr && target->virAddr == nullptr && target->fd >= 0 && target->size > 0) {
                    mappedAddr = mmap(nullptr, static_cast<size_t>(target->size), PROT_READ | PROT_WRITE, MAP_SHARED, target->fd, 0);
                    if (mappedAddr != MAP_FAILED && mappedAddr != nullptr) {
                        ownsMapping = true;
                    } else {
                        mappedAddr = nullptr;
                    }
                }
                void* virAddr = (target != nullptr && target->virAddr != nullptr) ? target->virAddr : mappedAddr;
                if (target == nullptr || virAddr == nullptr || target->stride < width * 4 || target->height < height) {
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "target invalid target=%{public}d virAddr=%{public}d fd=%{public}d size=%{public}d stride=%{public}d needStride=%{public}d bufHeight=%{public}d needHeight=%{public}d",
                        target != nullptr, virAddr != nullptr, target != nullptr ? target->fd : -1, target != nullptr ? target->size : -1,
                        target != nullptr ? target->stride : -1, width * 4, target != nullptr ? target->height : -1, height);
                    if (ownsMapping) munmap(mappedAddr, static_cast<size_t>(target->size));
                    if (fence >= 0) close(fence);
                    if (OH_NativeWindow_NativeWindowAbortBuffer(window_, buffer) != 0) {
                        MarkRendererFailed();
                        Dispatch("error", "MPV display buffer abort failed");
                        break;
                    }
                    continue;
                }
                if (geometryDirty) {
                    OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG,
                        "SurfaceResize session=%{public}llu generation=%{public}llu backend=sw requested=%{public}dx%{public}d actual=%{public}dx%{public}d stride=%{public}d",
                        static_cast<unsigned long long>(surfaceSessionHandle_), static_cast<unsigned long long>(generation_),
                        width, height, target->width, target->height, target->stride);
                }
                for (int row = 0; row < height; ++row) {
                    memcpy(static_cast<uint8_t*>(virAddr) + static_cast<size_t>(row) * target->stride, pixels.data() + static_cast<size_t>(row) * stride, stride);
                }
                if (ownsMapping) munmap(mappedAddr, static_cast<size_t>(target->size));
                Region region{};
                Region::Rect rect = {0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
                region.rects = &rect;
                region.rectNumber = 1;
                // CPU 写入已完成；release fence 已消费，不能作为 acquire fence 复用。
                int flushRc = OH_NativeWindow_NativeWindowFlushBuffer(window_, buffer, -1, region);
                if (flushRc != 0) {
                    int abortRc = OH_NativeWindow_NativeWindowAbortBuffer(window_, buffer);
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "MpvBuffer flush failed rc=%{public}d abortRc=%{public}d", flushRc, abortRc);
                    if (abortRc == 0 && ++consecutiveFlushFailures == 1) {
                        redrawPending = true;
                        continue;
                    }
                    MarkRendererFailed();
                    Dispatch("error", "MPV display buffer presentation failed");
                    break;
                }
                consecutiveFlushFailures = 0;
            } else {
                // PixelMap 回调路径：NativeWindow 不可用时的兜底方案
                // 将帧数据存入内存，ArkTS 通过 getFrameData() 获取并显示
                {
                    std::lock_guard<std::mutex> lock(frameMutex_);
                    if (pendingFrame_.size() != static_cast<size_t>(width * height * 4)) {
                        pendingFrame_.resize(width * height * 4);
                    }
                    memcpy(pendingFrame_.data(), pixels.data(), pendingFrame_.size());
                    frameWidth_ = width;
                    frameHeight_ = height;
                    frameReady_ = true;
                }
            }

            redrawPending = false;
            if (!firstFrameSent_.exchange(true)) {
                Dispatch("state", "playing");
            }
        }
        DestroyRenderer();
    }

    public:
    napi_value GetFrameData(napi_env env)
    {
        std::lock_guard<std::mutex> lock(frameMutex_);
        if (OperationAdmissionError()) return nullptr;
        if (!frameReady_ || pendingFrame_.empty()) return nullptr;
        napi_value result = nullptr;
        napi_create_object(env, &result);
        napi_value widthVal = nullptr, heightVal = nullptr;
        napi_create_int32(env, frameWidth_, &widthVal);
        napi_create_int32(env, frameHeight_, &heightVal);
        napi_set_named_property(env, result, "width", widthVal);
        napi_set_named_property(env, result, "height", heightVal);
        napi_value arrayBuffer = nullptr;
        void* data = nullptr;
        napi_create_arraybuffer(env, pendingFrame_.size(), &data, &arrayBuffer);
        memcpy(data, pendingFrame_.data(), pendingFrame_.size());
        napi_set_named_property(env, result, "data", arrayBuffer);
        frameReady_ = false;
        return result;
    }

    void MarkRendererFailed(const char* code = "SURFACE_UNAVAILABLE")
    {
        std::lock_guard<std::mutex> lock(rendererMutex_);
        rendererFailureCode_ = code;
        rendererReady_ = false;
        rendererFailed_ = true;
        rendererReadyCv_.notify_one();
    }

    void StopRendererLocked()
    {
        { std::lock_guard<std::mutex> lock(rendererMutex_); stopRenderer_ = true; renderCondition_.notify_one(); }
        if (renderThread_.joinable()) renderThread_.join();
        // Vulkan 绑定线程已返回，不会像 GL/SW 循环那样释放桥持有的窗口引用。
        if (renderBackend_ == vidall::render::RenderBackend::Vulkan) DestroyRenderer();
        rendererReady_ = false;
        geometryDirty_ = false;
    }

    void DestroyRenderer()
    {
        vidall::runtime::ParkIfTerminal(IsRecoverySession());
        if (renderer_ != nullptr) {
            mpv_render_context_set_update_callback(renderer_, nullptr, nullptr);
            vidall::runtime::ParkIfTerminal(IsRecoverySession());
            mpv_render_context_free(renderer_);
            vidall::runtime::ParkIfTerminal(IsRecoverySession());
            renderer_ = nullptr;
        }
        if (eglDisplay_ != EGL_NO_DISPLAY) {
            eglMakeCurrent(eglDisplay_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            vidall::runtime::ParkIfTerminal(IsRecoverySession());
            if (eglSurface_ != EGL_NO_SURFACE) {
                eglDestroySurface(eglDisplay_, eglSurface_);
                vidall::runtime::ParkIfTerminal(IsRecoverySession());
                eglSurface_ = EGL_NO_SURFACE;
            }
            if (eglContext_ != EGL_NO_CONTEXT) {
                eglDestroyContext(eglDisplay_, eglContext_);
                vidall::runtime::ParkIfTerminal(IsRecoverySession());
                eglContext_ = EGL_NO_CONTEXT;
            }
            eglTerminate(eglDisplay_);
            vidall::runtime::ParkIfTerminal(IsRecoverySession());
            eglDisplay_ = EGL_NO_DISPLAY;
        }
        if (window_ != nullptr) {
            OH_NativeWindow_DestroyNativeWindow(window_);
            vidall::runtime::ParkIfTerminal(IsRecoverySession());
            window_ = nullptr;
        }
    }

    void CloseCallbackLocked()
    {
        // release 仍允许 NAPI 回收队列；关闭标记使已有 state/position/error 全部只释放数据。
        if (callbackOpen_) callbackOpen_->store(false);
        if (callbackMailbox_) callbackMailbox_->Close();
        if (eventTsfn_ != nullptr) { napi_release_threadsafe_function(eventTsfn_, napi_tsfn_release); eventTsfn_ = nullptr; }
        callbackMailbox_.reset();
    }

    CallbackTicket callbackMailbox_;
    std::shared_ptr<std::atomic<bool>> callbackOpen_;
    std::shared_ptr<vidall::runtime::SessionIsolation> isolation_;
    std::shared_ptr<vidall::runtime::SessionIsolation> executor_;
    vidall::smb::Registry smb_; // 必须比 player_ 长寿，销毁 mpv 期间仍可能结束回调。
    std::unique_ptr<mpv_handle, decltype(&mpv_terminate_destroy)> player_{nullptr, mpv_terminate_destroy};
    bool diagnosticsStopped_ = true; // lifecycleMutex_ 保护，stop 返回后立即屏蔽残留属性。
    std::mutex lifecycleMutex_;
    std::mutex rendererMutex_;
    std::condition_variable rendererReadyCv_;
    std::condition_variable renderCondition_;
    std::thread eventThread_;
    std::thread renderThread_;
    std::atomic<bool> stopEvents_{false};
    bool stopRenderer_ = false;
    bool renderRequested_ = false;
    std::atomic<bool> geometryDirty_{false};
    // issue #73：mpv_initialize 是否已在首次 Attach 完成（wid 提前注入后）。只在
    // lifecycleMutex_ 内读写，故用普通 bool 即可。
    bool mpvInitialized_ = false;
    vidall::render::RenderBackend renderBackend_ = vidall::render::RenderBackend::Unavailable;
    std::atomic<bool> rendererReady_{false};
    std::atomic<bool> rendererFailed_{false};
    const char* rendererFailureCode_ = "SURFACE_UNAVAILABLE";
    std::atomic<bool> released_{false};
    std::atomic<std::uint64_t> surfaceSessionHandle_{0};
    std::string surfaceId_;
    std::atomic<std::uint64_t> generation_{0};
    std::mutex completionMutex_;
    std::uint64_t completionEpoch_ = 0;
    int64_t completionEntry_ = -1;
    bool completionReplied_ = false;
    bool completionWebDavTrust_ = false; // completionMutex_ 下与实际加载命令绑定。
    std::atomic<bool> webDavTrustRestricted_{false};
    std::vector<mpv_event_end_file> completionEnded_;
    std::atomic<std::uint64_t> eventEpoch_{0};
    std::atomic<std::uint64_t> eventSequence_{0};
    std::atomic<int> width_{0};
    std::atomic<int> height_{0};
    // videoWidth_/videoHeight_ 只在 EventLoop 所在的事件线程读写，无需原子操作。
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    // video-params 扩展字段缓存（只在 EventLoop 读写，无需原子操作）
    std::string vpPixfmt_;
    std::string vpHwPixfmt_; // mpv video-params "hw-pixelformat"：硬件输出像素格式
    int vpBitDepth_ = 0;
    std::string vpPrimaries_;
    std::string vpTransfer_;
    std::string vpMatrix_;
    std::string vpVideoRange_; // 从 sig-peak 推断：>1.0→HDR，=1.0→SDR，其他→Unknown
    double vpFps_ = 0;
    int vpRotate_ = 0;
    std::string vpAspect_;
    bool vpInterlaced_ = false;
    std::string vpColorLevels_; // mpv video-params "colorlevels"：limited/full
    double vpBitrate_ = 0; // mpv "video-bitrate"：实时视频码率（bps）
    // audio-params 缓存（只在 EventLoop 读写，无需原子操作）
    int apSamplerate_ = 0;
    std::string apChannels_; // 声道布局字符串，如 "stereo"/"5.1"
    int apChannelCount_ = 0;
    std::string apFormat_; // 采样格式，如 "s16"/"float"
    double apBitrate_ = 0; // mpv "audio-bitrate"：实时音频码率（bps）
    // time-pos/duration 缓存（只在 EventLoop 读写，无需原子操作）。单位：秒。
    // time-pos 在播放中可能为负（mpv 初始化阶段）或缺失（无媒体），用 -1.0 表示尚未收到。
    double positionSeconds_ = -1.0;
    double durationSeconds_ = -1.0;
    // 上一次已 Dispatch 的 positionMs/durationMs，用于同值去抖（避免 mpv 重复上报相同值）。
    long long lastPositionMs_ = -1;
    long long lastDurationMs_ = -1;
    // position 派发开关：仅在新文件 FILE_LOADED 后为 true，抑制切源期间旧文件残留
    // 的 time-pos。Load() 与 END_FILE 置 false，FILE_LOADED 置 true。跨线程读写故用原子。
    std::atomic<bool> positionActive_{false};
    std::atomic<bool> firstFrameSent_{false};
    OHNativeWindow* window_ = nullptr;
    mpv_render_context* renderer_ = nullptr;
    std::atomic<bool> isSwRenderer_{false}; // true = SW 软件渲染（模拟器/无GL/升级失败），false = GL 渲染（真机）；事件线程读取需原子
    std::shared_ptr<std::atomic<std::uint64_t>> hwEvidenceFence_ =
        std::make_shared<std::atomic<std::uint64_t>>(2);
    bool hwObservationBound_ = false, hwObservationEverBound_ = false; // lifecycleMutex_
    std::atomic<bool> hwObservationFaulted_{false}, hwObservationMediaActive_{false};
    std::atomic<bool> hwPolicyDisabled_{false}, hwPolicyKnown_{true};
    std::atomic<bool> hardwareDecodingRequested_{false}; // ArkTS 层是否请求了硬件解码
    // PixelMap fallback（模拟器 SW 渲染路径，NativeWindow 不可用时将帧数据暴露给 ArkTS）
    std::mutex frameMutex_;
    std::vector<uint8_t> pendingFrame_;
    int frameWidth_ = 0;
    int frameHeight_ = 0;
    bool frameReady_ = false;
    // EGL 渲染上下文（GL 渲染路径，支持 ohcodec 硬件解码输出到 GL texture）
    EGLDisplay eglDisplay_ = EGL_NO_DISPLAY;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    EGLContext eglContext_ = EGL_NO_CONTEXT;
    EGLConfig eglConfig_ = nullptr;
    std::mutex callbackMutex_;
    napi_threadsafe_function eventTsfn_ = nullptr;
};
#endif

std::mutex gSessionsMutex;
#if VIDALL_MPV_AVAILABLE
std::unordered_map<std::uint64_t, std::shared_ptr<NativeSession>> gSessions;
#endif
std::uint64_t gNextSessionId = 1;

#if VIDALL_MPV_AVAILABLE
std::shared_ptr<NativeSession> FindSession(std::uint64_t handle, napi_env env = nullptr)
{
    std::lock_guard<std::mutex> lock(gSessionsMutex);
    const auto session = gSessions.find(handle);
    if (session == gSessions.end()) return nullptr;
    auto owner = session->second->Environment();
    return owner && owner->Matches(env) ? session->second : nullptr;
}
#endif

class NativeSession;
// 票据状态及 handle 发布都在 gSessionsMutex 下读写。
struct SessionCreation {
    std::uint64_t generation = 0;
    bool compatible = false;
    bool cancelled = false;
    std::uint64_t handle = 0;
};
void CancelCreation(const std::shared_ptr<SessionCreation>& creation)
{
#if VIDALL_MPV_AVAILABLE
    if (!creation) return;
    std::shared_ptr<NativeSession> retired;
    {
        std::lock_guard<std::mutex> lock(gSessionsMutex);
        creation->cancelled = true;
        auto it = gSessions.find(creation->handle);
        if (it != gSessions.end()) { retired = std::move(it->second); gSessions.erase(it); }
    }
#endif
}
struct NativeWork {
    std::shared_ptr<SessionCreation> creation;
    std::shared_ptr<vidall::runtime::SessionIsolation> bootstrap;
    std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment;
    bool compatibleCreation = false;
    const char* AdmissionError() const {
        if (!environment || !environment->IsOpen()) return "RUNTIME_ENV_CLOSED";
        if (creation) {
            if (creation->generation) return vidall::runtime::SessionAdmissionError(creation->generation, creation->compatible);
            const char* error = vidall::runtime::AdmissionError(creation->compatible);
            return error ? error : "PLAYER_RECOVERY_PENDING";
        }
#if VIDALL_MPV_AVAILABLE
        if (pinned) return retire ? pinned->RuntimeAdmissionError() : pinned->OperationAdmissionError();
#endif
        return vidall::runtime::AdmissionError(compatibleCreation);
    }
    std::shared_ptr<vidall::runtime::WorkBudget> budget;
    std::shared_ptr<NativeSession> pinned;
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    std::function<NativeResult()> operation;
    NativeResult result{false, 0, "NATIVE_PLAYBACK_FAILED"};
    bool admit = true;
    bool retire = false;
};
napi_value QueueNative(napi_env env, std::uint64_t handle, std::function<NativeResult()> operation, bool admit = true, bool retire = false,
                       std::shared_ptr<NativeSession> pinned = {}, bool compatibleCreation = false, std::shared_ptr<SessionCreation> creation = {},
                       std::shared_ptr<vidall::runtime::SessionIsolation> bootstrap = {})
{
    auto data = std::make_unique<NativeWork>(); data->operation = std::move(operation); data->result.handle = handle; data->admit = admit; data->retire = retire;
    data->creation = std::move(creation); data->bootstrap = std::move(bootstrap);
    data->environment = vidall::runtime::EnvironmentLifetime::Current(env);
    data->pinned = std::move(pinned);
    data->compatibleCreation = compatibleCreation;
#if VIDALL_MPV_AVAILABLE
    if (!data->pinned && handle) data->pinned = FindSession(handle, env);
#endif
    napi_value promise = nullptr;
    if (napi_create_promise(env, &data->deferred, &promise) != napi_ok) return nullptr;
    if (!data->environment || !data->environment->IsOpen()) {
        napi_resolve_deferred(env, data->deferred, CreateResult(env, {false, handle, "RUNTIME_ENV_CLOSED"})); return promise;
    }
#if VIDALL_MPV_AVAILABLE
    if (handle && !data->pinned && !retire) {
        napi_resolve_deferred(env, data->deferred, CreateResult(env, {false, handle, "RELEASED"})); return promise;
    }
#endif
    if (admit) if (const char* error = data->AdmissionError()) {
        napi_resolve_deferred(env, data->deferred, CreateResult(env, {false, handle, error})); return promise;
    }
    auto pool = retire ? vidall::runtime::WorkBudget::Pool::Closing : vidall::runtime::WorkBudget::Pool::Standard;
#if VIDALL_MPV_AVAILABLE
    if (!retire && ((data->pinned && data->pinned->IsRecoverySession()) ||
                   (compatibleCreation && vidall::runtime::Snapshot().state == 4)))
        pool = vidall::runtime::WorkBudget::Pool::Recovery;
#endif
    data->budget = vidall::runtime::WorkBudget::Acquire(pool);
    if (!data->budget) {
        napi_resolve_deferred(env, data->deferred, CreateResult(env, {false, handle, "NATIVE_WORK_QUEUE_FULL"}));
        return promise;
    }
    auto execute = [](napi_env, void* p) {
        auto* d = static_cast<NativeWork*>(p);
        if (!d->environment->IsOpen()) { d->result.code = "RUNTIME_ENV_CLOSED"; return; }
        if (d->admit) if (const char* error = d->AdmissionError()) { d->result.code = error; return; }
        try {
#if VIDALL_MPV_AVAILABLE
            auto session = d->pinned;
            auto isolation = session ? session->Executor() : d->bootstrap;
            if (isolation) {
                auto result = std::make_shared<NativeResult>(d->result);
                auto task = [result, session, budget = d->budget, retire = d->retire, op = std::move(d->operation)] {
                    // 等待前一操作期间可能发生邮箱失败；实际进入 mpv 前再次准入。
                    if (session) {
                        const char* error = retire ? session->RuntimeAdmissionError() : session->OperationAdmissionError();
                        if (error) { *result = {false, result->handle, error}; return; }
                    }
                    *result = op();
                };
                if (isolation->Run(std::move(task), std::chrono::seconds(5), d->retire)) {
                    d->result = *result;
                } else {
                    CancelCreation(d->creation);
                    const char* reason = isolation->IsQuarantined() ? "SESSION_QUARANTINED" : "NATIVE_WORK_TIMEOUT";
                    d->result = {false, d->result.handle, reason};
                    OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                        "OHCodec session=%{public}llu release=%{public}d status=%{public}s",
                        static_cast<unsigned long long>(d->result.handle), d->retire, reason);
                    if (d->retire) {
                        session->CloseIsolatedCallbacks();
                        std::lock_guard<std::mutex> lock(gSessionsMutex);
                        gSessions.erase(d->result.handle);
                        d->result = {true, d->result.handle, "RELEASED"};
                    }
                }
            } else
#endif
            {
                d->result = d->operation();
            }
        } catch (...) { d->result = {false, d->result.handle, "NATIVE_PLAYBACK_FAILED"}; }
        // 最后 shared_ptr 在后台释放，不能把析构/常规 Release 带回 UI complete。
        d->operation = nullptr;
        if (d->admit) if (const char* error = d->AdmissionError()) d->result = {false, d->result.handle, error};
    };
    auto complete = [](napi_env env, napi_status status, void* p) {
        std::unique_ptr<NativeWork> d(static_cast<NativeWork*>(p));
        if (!d->environment || !d->environment->IsOpen()) {
            CancelCreation(d->creation);
            // complete 由 NAPI 在有效环境中执行；仅归还 work，不再访问 JS Promise。
            napi_delete_async_work(env, d->work);
            return;
        }
        if (status != napi_ok) d->result = {false, d->result.handle, "NATIVE_WORK_CANCELLED"};
        if (d->admit) if (const char* error = d->AdmissionError()) d->result = {false, d->result.handle, error};
        if (!d->result.ok) CancelCreation(d->creation);
        napi_resolve_deferred(env, d->deferred, CreateResult(env, d->result)); napi_delete_async_work(env, d->work);
    };
    napi_status rc = napi_create_async_work(env, nullptr, CreateString(env, "VidAllNative"), execute, complete, data.get(), &data->work);
    if (rc == napi_ok) rc = napi_queue_async_work(env, data->work);
    if (rc != napi_ok) { if (data->work) napi_delete_async_work(env, data->work); napi_resolve_deferred(env, data->deferred, CreateResult(env, {false, handle, "NATIVE_WORK_QUEUE_FAILED"})); }
    else data.release();
    return promise;
}
#if VIDALL_MPV_AVAILABLE
void DeleteSession(NativeSession* session)
{
    // terminal 对象整体保留；不触发成员 thread/unique_ptr 的隐式析构。
    if (vidall::runtime::Snapshot().state == 4 && session->RuntimeAdmissionError()) return;
    auto isolation = session->Executor();
    if (isolation && isolation->IsQuarantined()) return;
    // 软件解码同样可能等待图形资源；最后引用可来自环境清理，统一后台析构。
    // 启动失败时保留对象，不能在环境线程回退到同步释放。
    try { std::thread([session] { delete session; }).detach(); }
    catch (...) {
        if (isolation) isolation->Quarantine();
        OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG,
                     "Background session destruction unavailable; retaining native resources");
    }
}
#endif
napi_value ConfigureRuntime(napi_env env, napi_callback_info info)
{
    napi_value args[3] = {nullptr}; size_t argc = 0;
    std::string root, policy = "controlled-app-exit"; int64_t deadline = 0;
    if (!GetArguments(env, info, 3, args, argc) || argc < 2 || argc > 3 || !ReadString(env,args[0],root) || napi_get_value_int64(env,args[1],&deadline) != napi_ok) return nullptr;
    if (argc == 3 && !ReadString(env,args[2],policy)) return nullptr;
    std::shared_ptr<vidall::runtime::SessionIsolation> executor;
    try {
        static const auto shared = vidall::runtime::SessionIsolation::Acquire(
            vidall::runtime::SessionIsolation::Pool::Runtime);
        executor = shared;
    } catch (...) {
        OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, "Runtime executor unavailable");
    }
    const bool available = static_cast<bool>(executor);
    return QueueNative(env, 0, [root,deadline,policy,available]() -> NativeResult {
        if (!available) return {false,0,"NATIVE_PLAYBACK_FAILED"};
        if (deadline < 1000 || deadline > 10000) return {false,0,"RUNTIME_CONFIG_INVALID"};
        if (policy != "controlled-app-exit" && policy != "preserve-host") return {false,0,"RUNTIME_CONFIG_INVALID"};
        const char* error = vidall::runtime::Configure(root,static_cast<unsigned>(deadline),
            policy == "preserve-host" ? vidall::runtime::TerminalPolicy::PreserveHost :
                                       vidall::runtime::TerminalPolicy::ControlledAppExit);
        return {error == nullptr, 0, error ? error : "OK"};
    }, false, false, {}, false, {}, executor);
}
napi_value GetRuntimeStatus(napi_env env, napi_callback_info)
{
    auto s = vidall::runtime::Snapshot(); const char* names[] = {"unconfigured","configuring","ready","failed","terminal"};
    std::string json = std::string("{\"state\":\"") + names[s.state] + "\"";
    if (s.state == 4) {
        json += ",\"terminal\":{\"stage\":" + std::to_string(s.stage) + ",\"platformError\":" + std::to_string(s.platformError) + ",\"firstObservedMs\":" + std::to_string(s.firstObservedMs) + ",\"deadlineMs\":" + std::to_string(s.deadlineMs) + ",\"ownerTag\":\"" + std::to_string(s.ownerTag) + "\"";
        json += ",\"attribution\":{\"state\":\"";
        if (s.faultSession && s.faultLoad) {
            json += "known\",\"sessionId\":\"" + std::to_string(s.faultSession) +
                "\",\"loadGeneration\":\"" + std::to_string(s.faultLoad) + "\"}}";
        } else json += "unknown\"}}";
    }
    if (s.state == 4 && s.preservesHost) {
        const char* recovery = s.recoveryState == 2 ? "ready" : s.recoveryState == 3 ? "timeout" : "pending";
        json += std::string(",\"recovery\":{\"state\":\"") + recovery + "\",\"generation\":" +
            std::to_string(vidall::runtime::CaptureGeneration()) + "}";
    }
    const auto history = vidall::runtime::Faults();
    json += ",\"faults\":[";
    for (unsigned i = 0; i < history.count; ++i) {
        const auto& fault = history.records[i];
        if (i) json += ",";
        json += "{\"sequence\":" + std::to_string(fault.sequence) + ",\"kind\":\"" +
            (fault.scope == 2 ? "process-terminal" : "session-quarantined") + "\",\"stage\":" +
            std::to_string(fault.stage) + ",\"platformError\":" + std::to_string(fault.platformError) +
            ",\"attribution\":{\"state\":\"";
        if (fault.sessionId && fault.loadGeneration) {
            json += "known\",\"sessionId\":\"" + std::to_string(fault.sessionId) +
                "\",\"loadGeneration\":\"" + std::to_string(fault.loadGeneration) + "\"}}";
        } else json += "unknown\"}}";
    }
    return CreateString(env,json+"]}");
}

napi_value CreateSession(napi_env env, napi_callback_info info)
{
    napi_value args[8] = {nullptr}; size_t argc = 8;
    int64_t expectedGeneration = -1;
    bool perfObservation = false;
    std::string fontsDir, hwdec, toneMapping, hdrComputePeak, playbackMode = "standard", hdrPeakTiming = "same-frame";
    if (napi_get_cb_info(env, info, &argc, args, nullptr, nullptr) == napi_ok) {
        if (argc >= 1) ReadString(env, args[0], fontsDir);
        if (argc >= 2) ReadString(env, args[1], hwdec);
        if (argc >= 3) ReadString(env, args[2], toneMapping);
        if (argc >= 4) ReadString(env, args[3], hdrComputePeak);
        if (argc >= 5 && !ReadString(env, args[4], playbackMode)) return nullptr;
        if (argc >= 6 && (napi_get_value_int64(env,args[5],&expectedGeneration) != napi_ok ||
                         expectedGeneration < 1 || expectedGeneration > 2)) return nullptr;
        if (argc >= 7 && napi_get_value_bool(env, args[6], &perfObservation) != napi_ok) return nullptr;
        if (argc >= 8 && (!ReadString(env, args[7], hdrPeakTiming) ||
                          (hdrPeakTiming != "same-frame" && hdrPeakTiming != "delayed"))) return nullptr;
    }
#if VIDALL_MPV_AVAILABLE
    auto environment = vidall::runtime::EnvironmentLifetime::Current(env);
    auto creation = std::make_shared<SessionCreation>();
    std::shared_ptr<vidall::runtime::SessionBudget> budget;
    std::shared_ptr<vidall::runtime::SessionIsolation> executor;
    const bool compatible = playbackMode == "compatible";
    creation->generation = expectedGeneration > 0 ? static_cast<std::uint64_t>(expectedGeneration) :
        vidall::runtime::CaptureGeneration();
    creation->compatible = compatible;
    const char* allocationError = nullptr;
    if (playbackMode != "standard" && !compatible) allocationError = "INVALID_PLAYBACK_MODE";
    else if (environment && environment->IsOpen() &&
             !vidall::runtime::SessionAdmissionError(creation->generation, compatible)) {
        try {
            const bool recovery = compatible && creation->generation > 1;
            budget = vidall::runtime::SessionBudget::Acquire(compatible, recovery);
            if (budget) executor = vidall::runtime::SessionIsolation::Acquire(recovery ?
                vidall::runtime::SessionIsolation::Pool::Recovery : compatible ?
                vidall::runtime::SessionIsolation::Pool::Compatible : vidall::runtime::SessionIsolation::Pool::Standard);
            if (!budget || !executor) allocationError = "SESSION_RESOURCE_LIMIT";
        } catch (...) { allocationError = "NATIVE_PLAYBACK_FAILED"; }
    }
    return QueueNative(env, 0, [=]() mutable -> NativeResult {
    if (allocationError) return {false,0,allocationError};
    {
        std::lock_guard<std::mutex> lock(gSessionsMutex);
        if (creation->cancelled || !environment || !environment->IsOpen()) return {false,0,"RUNTIME_ENV_CLOSED"};
    }
    std::shared_ptr<NativeSession> session(new NativeSession(), DeleteSession);
    session->SetEnvironment(environment);
    session->SetBudget(budget);
    session->SetExecutor(executor);
    if (session->RuntimeGeneration() != creation->generation) return {false,0,"PLAYER_TERMINAL"};
    if (const char* error = vidall::runtime::SessionAdmissionError(session->RuntimeGeneration(), compatible))
        return NativeResult{false, 0, error};
    {
        std::lock_guard<std::mutex> lock(gSessionsMutex);
        if (creation->cancelled || !environment->IsOpen()) return {false,0,"RUNTIME_ENV_CLOSED"};
    }
    if (!session->Initialize(fontsDir, hwdec, toneMapping, hdrComputePeak, playbackMode, perfObservation, hdrPeakTiming)) return NativeResult{false, 0, "NATIVE_PLAYBACK_FAILED"};
    std::lock_guard<std::mutex> lock(gSessionsMutex);
    // 清理、超时撤销和发布共用同一把锁，不留下迟到的不可达 handle。
    if (creation->cancelled || !environment->IsOpen()) return NativeResult{false,0,"RUNTIME_ENV_CLOSED"};
    const std::uint64_t handle = gNextSessionId++;
    creation->handle = handle;
    gSessions.emplace(handle, std::move(session));
    return NativeResult{true, handle, "OK"};
    }, true, false, {}, compatible, creation, executor);
#else
    return CreateResult(env, {false, 0, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value ReleaseSession(napi_env env, napi_callback_info info)
{
    napi_value args[1] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0;
    if (!GetArguments(env, info, 1, args, argc) || argc != 1 || !ReadHandle(env, args[0], handle)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    // 控制权移交前拿到强引用，调用方超时并移除 handle 后后台仍能关闭正确实例。
    auto session = FindSession(handle, env);
    return QueueNative(env, handle, [session, handle]() -> NativeResult {
    if (!session) return NativeResult{true, handle, "ALREADY_RELEASED"};
    session->Release();
    if (const char* error = session->RuntimeAdmissionError()) return NativeResult{false, handle, error};
    { std::lock_guard<std::mutex> lock(gSessionsMutex); gSessions.erase(handle); }
    return NativeResult{true, handle, "RELEASED"};
    }, true, true, session);
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value WithSurface(napi_env env, napi_callback_info info, int operation)
{
    napi_value args[5] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; std::string component;
    int64_t generation = 0, width = 0, height = 0;
    if (!GetArguments(env, info, 5, args, argc) || argc != 5 || !ReadHandle(env, args[0], handle) || !ReadString(env, args[1], component) ||
        napi_get_value_int64(env, args[2], &generation) != napi_ok || napi_get_value_int64(env, args[3], &width) != napi_ok || napi_get_value_int64(env, args[4], &height) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    if (session == nullptr) return NativeResult{false, handle, "RELEASED"};
    return operation == 0 ? session->Attach(component, generation, width, height, handle) : session->Resize(generation, width, height, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}
napi_value AttachSurface(napi_env env, napi_callback_info info) { return WithSurface(env, info, 0); }
napi_value ResizeSurface(napi_env env, napi_callback_info info) { return WithSurface(env, info, 1); }

napi_value DetachSurface(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; int64_t generation = 0;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) || napi_get_value_int64(env, args[1], &generation) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env); return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->Detach(generation, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value Load(napi_env env, napi_callback_info info)
{
    // 容量故意大于所有合法组合，拒绝超额混合参数而非截断到旧 pin 形式。
    napi_value args[14] = {nullptr};
    double requestedGeneration = 0; size_t argc = 0; std::uint64_t handle = 0;
    std::string uri; std::string headerFields; std::string smbUsername; std::string smbPassword;
    std::string trustOrigin, certificatePemPath, certificatePemSha256, certificateDerSha256, peerName;
    std::string ignoreMode, ignoreOrigin;
    if (!GetArguments(env, info, 14, args, argc) || (argc != 5 && argc != 6 && argc != 8 && argc != 11) || !ReadHandle(env, args[0], handle) ||
        !ReadString(env, args[1], uri) || !ReadString(env, args[2], headerFields) ||
        !ReadString(env, args[3], smbUsername) || !ReadString(env, args[4], smbPassword)) return nullptr;
    if (argc >= 6 && (napi_get_value_double(env, args[5], &requestedGeneration) != napi_ok ||
        !std::isfinite(requestedGeneration) || requestedGeneration < 1 || requestedGeneration > 9007199254740991.0 ||
        std::floor(requestedGeneration) != requestedGeneration)) return nullptr;
    if (argc == 8 && (!ReadString(env, args[6], ignoreMode) || !ReadString(env, args[7], ignoreOrigin) ||
        ignoreMode != "ignore_certificate" || ignoreOrigin.empty())) return nullptr;
    if (argc == 11 && (!ReadString(env, args[6], trustOrigin) || !ReadString(env, args[7], certificatePemPath) ||
        !ReadString(env, args[8], certificatePemSha256) || !ReadString(env, args[9], certificateDerSha256) ||
        !ReadString(env, args[10], peerName) || trustOrigin.empty() || certificatePemPath.empty() ||
        certificatePemSha256.empty() || certificateDerSha256.empty() || peerName.empty())) return nullptr;
    const auto loadGeneration = static_cast<std::uint64_t>(requestedGeneration);
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    if (session != nullptr) {
        NativeResult result = session->Load(uri, headerFields, smbUsername, smbPassword, handle, loadGeneration,
                                            trustOrigin, certificatePemPath, certificatePemSha256, certificateDerSha256, peerName,
                                            ignoreMode, ignoreOrigin);
        smbUsername.assign(smbUsername.size(), '\0');
        smbPassword.assign(smbPassword.size(), '\0');
        return result;
    }
    return NativeResult{false, handle, "RELEASED"};
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value Control(napi_env env, napi_callback_info info, int action)
{
    napi_value args[1] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0;
    if (!GetArguments(env, info, 1, args, argc) || argc != 1 || !ReadHandle(env, args[0], handle)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    if (session == nullptr) return NativeResult{false, handle, "RELEASED"};
    NativeResult result = action == 1 ? session->Play(handle) : (action == 2 ? session->Pause(handle) : session->Stop(handle));
    return result;
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}
napi_value Play(napi_env env, napi_callback_info info) { return Control(env, info, 1); }
napi_value Pause(napi_env env, napi_callback_info info) { return Control(env, info, 2); }
napi_value Stop(napi_env env, napi_callback_info info) { return Control(env, info, 0); }

napi_value SeekRelative(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; double seconds = 0;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) ||
        napi_get_value_double(env, args[1], &seconds) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SeekRelative(seconds, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value SeekPercent(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; double percent = 0;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) ||
        napi_get_value_double(env, args[1], &percent) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SeekPercent(percent, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value SetRate(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; double rate = 0;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) ||
        napi_get_value_double(env, args[1], &rate) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SetRate(rate, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value SetPropertyString(napi_env env, napi_callback_info info)
{
    napi_value args[3] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; std::string property; std::string value;
    if (!GetArguments(env, info, 3, args, argc) || argc != 3 || !ReadHandle(env, args[0], handle) ||
        !ReadString(env, args[1], property) || !ReadString(env, args[2], value)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SetPropertyString(property, value, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value SetAudioFilter(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; std::string filter;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) ||
        !ReadString(env, args[1], filter)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SetAudioFilter(filter, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value SetVolume(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; double volume = 0;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) ||
        napi_get_value_double(env, args[1], &volume) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SetVolume(volume, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value SelectTrack(napi_env env, napi_callback_info info)
{
    napi_value args[3] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; std::string kind; int64_t trackId = 0;
    if (!GetArguments(env, info, 3, args, argc) || argc != 3 || !ReadHandle(env, args[0], handle) ||
        !ReadString(env, args[1], kind) || napi_get_value_int64(env, args[2], &trackId) != napi_ok) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SelectTrack(kind, trackId, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

napi_value AddExternalTrack(napi_env env, napi_callback_info info, const char* kind)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0; std::string uri;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle) ||
        !ReadString(env, args[1], uri)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    return QueueNative(env, handle, [=]() mutable -> NativeResult {
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    return session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->AddExternalTrack(kind, uri, handle);
    });
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}
napi_value AddExternalAudio(napi_env env, napi_callback_info info) { return AddExternalTrack(env, info, "audio"); }
napi_value AddExternalSubtitle(napi_env env, napi_callback_info info) { return AddExternalTrack(env, info, "subtitle"); }

napi_value SetEventCallback(napi_env env, napi_callback_info info)
{
    napi_value args[2] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0;
    if (!GetArguments(env, info, 2, args, argc) || argc != 2 || !ReadHandle(env, args[0], handle)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    if (session) if (const char* error = session->RuntimeAdmissionError()) return CreateResult(env,{false,handle,error});
    return CreateResult(env, session == nullptr ? NativeResult{false, handle, "RELEASED"} : session->SetEventCallback(env, args[1], handle));
#else
    return CreateResult(env, {false, handle, "FEATURE_UNSUPPORTED"});
#endif
}

// 工作线程只操作 C++ / mpv；NAPI 对象仅在完成回调中创建。
struct DiagnosticsWork {
    std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment;
    std::shared_ptr<vidall::runtime::WorkBudget> budget;
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    std::string json;
    std::string error;
    std::uint64_t handle = 0;
#if VIDALL_MPV_AVAILABLE
    std::shared_ptr<NativeSession> session;
#endif
};
napi_value GetDiagnostics(napi_env env, napi_callback_info info)
{
    napi_value args[1] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0;
    if (!GetArguments(env, info, 1, args, argc) || argc != 1 || !ReadHandle(env, args[0], handle)) return nullptr;
    auto environment = vidall::runtime::EnvironmentLifetime::Current(env);
    const char* admission = vidall::runtime::AdmissionError();
#if VIDALL_MPV_AVAILABLE
    auto session = FindSession(handle, env);
    if (session) admission = session->OperationAdmissionError();
#endif
    if (!environment || !environment->IsOpen()) admission = "RUNTIME_ENV_CLOSED";
    if (const char* code = admission) {
        napi_deferred deferred; napi_value promise, error;
        napi_create_promise(env,&deferred,&promise); napi_create_error(env,nullptr,CreateString(env,code),&error);
        napi_reject_deferred(env,deferred,error);return promise;
    }
    auto data = std::make_unique<DiagnosticsWork>();
    data->handle = handle;
    data->environment = environment;
#if VIDALL_MPV_AVAILABLE
    data->session = session;
#endif
    napi_value promise = nullptr;
    if (!Check(env, napi_create_promise(env, &data->deferred, &promise), "Diagnostics promise failed")) return nullptr;
    auto pool = vidall::runtime::WorkBudget::Pool::Standard;
#if VIDALL_MPV_AVAILABLE
    if (data->session && data->session->IsRecoverySession()) pool = vidall::runtime::WorkBudget::Pool::Recovery;
#endif
    data->budget = vidall::runtime::WorkBudget::Acquire(pool);
    if (!data->budget) {
        napi_value error = nullptr;
        napi_create_error(env, nullptr, CreateString(env, "NATIVE_WORK_QUEUE_FULL"), &error);
        napi_reject_deferred(env, data->deferred, error);
        return promise;
    }
    auto execute = [](napi_env, void* opaque) {
        auto* d = static_cast<DiagnosticsWork*>(opaque);
        if (!d->environment->IsOpen()) { d->error = "RUNTIME_ENV_CLOSED"; return; }
        try {
#if VIDALL_MPV_AVAILABLE
            if (const char* error = d->session ? d->session->RuntimeAdmissionError() : vidall::runtime::AdmissionError()) d->error = error;
            else if (!d->session) d->error = "DIAGNOSTICS_RELEASED";
            else if (auto isolation = d->session->Executor()) {
                auto json = std::make_shared<std::string>();
                auto task = [json, session = d->session, handle = d->handle, budget = d->budget] { *json = session->Diagnostics(handle); };
                if (isolation->Run(std::move(task), std::chrono::seconds(5))) d->json = *json;
                else d->error = "DIAGNOSTICS_READ_FAILED";
            } else d->json = d->session->Diagnostics(d->handle);
#else
            d->error = "DIAGNOSTICS_UNSUPPORTED";
#endif
        } catch (const std::exception& error) {
            // 只跨桥传递固定错误码，避免把底层异常中的媒体地址带出。
            const std::string code = error.what();
            d->error = (code == "DIAGNOSTICS_STALE" || code == "DIAGNOSTICS_RELEASED")
                ? code : "DIAGNOSTICS_READ_FAILED";
        }
        catch (...) { d->error = "DIAGNOSTICS_READ_FAILED"; }
    };
    auto complete = [](napi_env env, napi_status status, void* opaque) {
        std::unique_ptr<DiagnosticsWork> d(static_cast<DiagnosticsWork*>(opaque));
        if (!d->environment->IsOpen()) {
            napi_delete_async_work(env, d->work);
            return;
        }
        #if VIDALL_MPV_AVAILABLE
        if (d->session) if (const char* error = d->session->RuntimeAdmissionError()) d->error=error;
#else
        if (vidall::runtime::Snapshot().state == 4) d->error="PLAYER_TERMINAL";
#endif
        if (status != napi_ok || !d->error.empty()) {
            napi_value error = nullptr;
            napi_create_error(env, nullptr, CreateString(env, d->error.empty() ? "DIAGNOSTICS_CANCELLED" : d->error), &error);
            napi_reject_deferred(env, d->deferred, error);
        } else napi_resolve_deferred(env, d->deferred, CreateString(env, d->json));
        napi_delete_async_work(env, d->work);
    };
    napi_status status = napi_create_async_work(env, nullptr, CreateString(env, "VidAllDiagnostics"), execute, complete, data.get(), &data->work);
    if (status == napi_ok) status = napi_queue_async_work(env, data->work);
    if (status != napi_ok) {
        if (data->work) napi_delete_async_work(env, data->work);
        napi_value error = nullptr;
        napi_create_error(env, nullptr, CreateString(env, "DIAGNOSTICS_QUEUE_FAILED"), &error);
        napi_reject_deferred(env, data->deferred, error);
    } else data.release();
    return promise;
}

napi_value GetFrameData(napi_env env, napi_callback_info info)
{
    napi_value args[1] = {nullptr}; size_t argc = 0; std::uint64_t handle = 0;
    if (!GetArguments(env, info, 1, args, argc) || argc != 1 || !ReadHandle(env, args[0], handle)) return nullptr;
#if VIDALL_MPV_AVAILABLE
    std::shared_ptr<NativeSession> session = FindSession(handle, env);
    if (session && session->OperationAdmissionError()) return nullptr;
    return session ? session->GetFrameData(env) : nullptr;
#else
    return nullptr;
#endif
}

void CleanupSessions(void* context)
{
    std::unique_ptr<std::shared_ptr<vidall::runtime::EnvironmentLifetime>> owner(
        static_cast<std::shared_ptr<vidall::runtime::EnvironmentLifetime>*>(context));
    if (!owner || !*owner) return;
    auto environment = *owner;
    vidall::runtime::EnvironmentLifetime::Close(environment);
#if VIDALL_MPV_AVAILABLE
    std::unordered_map<std::uint64_t, std::shared_ptr<NativeSession>> sessions;
    const bool terminal = vidall::runtime::Snapshot().state == 4;
    {
        std::lock_guard<std::mutex> lock(gSessionsMutex);
        for (auto it = gSessions.begin(); it != gSessions.end();) {
            if (it->second->Environment() != environment) { ++it; continue; }
            it->second->CloseIsolatedCallbacks();
            // 只保留当前环境的旧终局实例；其他环境与新兼容代互不影响。
            if (terminal && it->second->RuntimeAdmissionError()) { ++it; continue; }
            sessions.emplace(it->first, std::move(it->second));
            it = gSessions.erase(it);
        }
    }
#endif
}

napi_value Init(napi_env env, napi_value exports)
{
    napi_property_descriptor descriptors[] = {
        {"configureRuntime", nullptr, ConfigureRuntime, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getRuntimeStatus", nullptr, GetRuntimeStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"createSession", nullptr, CreateSession, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"releaseSession", nullptr, ReleaseSession, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"attachSurface", nullptr, AttachSurface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"resizeSurface", nullptr, ResizeSurface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"detachSurface", nullptr, DetachSurface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"load", nullptr, Load, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"play", nullptr, Play, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"pause", nullptr, Pause, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"stop", nullptr, Stop, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"seekRelative", nullptr, SeekRelative, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"seekPercent", nullptr, SeekPercent, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setRate", nullptr, SetRate, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setPropertyString", nullptr, SetPropertyString, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setAudioFilter", nullptr, SetAudioFilter, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setVolume", nullptr, SetVolume, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"selectTrack", nullptr, SelectTrack, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"addExternalAudio", nullptr, AddExternalAudio, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"addExternalSubtitle", nullptr, AddExternalSubtitle, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setEventCallback", nullptr, SetEventCallback, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getDiagnostics", nullptr, GetDiagnostics, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getFrameData", nullptr, GetFrameData, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    auto environment = vidall::runtime::EnvironmentLifetime::Open(env);
    auto owner = std::make_unique<std::shared_ptr<vidall::runtime::EnvironmentLifetime>>(environment);
    if (!Check(env, napi_define_properties(env, exports, sizeof(descriptors) / sizeof(descriptors[0]), descriptors), "Failed to define native bridge exports.") ||
        !Check(env, napi_add_env_cleanup_hook(env, CleanupSessions, owner.get()), "Failed to register cleanup hook.")) {
        vidall::runtime::EnvironmentLifetime::Close(environment);
        return nullptr;
    }
    owner.release();
    return exports;
}
} // namespace

NAPI_MODULE(vidall_player_native, Init)
