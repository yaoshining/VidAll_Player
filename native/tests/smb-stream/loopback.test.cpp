#include "mpv_smb_stream.h"
#include <mpv/client.h>
#include <cassert>
#include <chrono>
#include <future>
#include <string>

using vidall::smb::Registry;
using namespace std::chrono_literals;

int main(int argc, char** argv)
{
    assert(argc == 3);
    const std::string mode(argv[1]), port(argv[2]);
    Registry player;
    if (mode == "cancel") {
        auto url = player.Stage("smb://127.0.0.1:" + port + "/share/file.mkv", "", "");
        auto loading = std::async(std::launch::async, [&] {
            mpv_stream_cb_info stream{};
            return Registry::Open(&player, url.data(), &stream);
        });
        std::this_thread::sleep_for(100ms);
        assert(loading.wait_for(0ms) != std::future_status::ready);
        player.Revoke();
        assert(loading.wait_for(500ms) == std::future_status::ready);
        assert(loading.get() == MPV_ERROR_LOADING_FAILED);
        return 0;
    }
    const std::string source = "smb://localhost:" + port + "/share/中文%20%23+%25.mkv";
    for (int i = 0; i < 20; ++i) {
        const bool auth = mode == "auth";
        auto url = player.Stage(source, auth ? "smb-test" : "", auth ? "fixture:pass" : "");
        mpv_stream_cb_info stream{};
        assert(Registry::Open(&player, url.data(), &stream) == 0);
        assert(stream.size_fn(stream.cookie) == 2000000);
        char buf[16000];
        for (int64_t offset : {0, 512001, 66100, 1999985}) {
            assert(stream.seek_fn(stream.cookie, offset) == offset);
            auto n = stream.read_fn(stream.cookie, buf, sizeof(buf));
            assert(n == (offset == 1999985 ? 15 : sizeof(buf)));
            for (int64_t j = 0; j < n; ++j) assert(buf[j] == (offset + j) % 127);
        }
        stream.close_fn(stream.cookie);
    }
    if (mode == "auth") {
        auto url = player.Stage(source, "smb-test", "wrong-fixture");
        mpv_stream_cb_info stream{};
        assert(Registry::Open(&player, url.data(), &stream) == MPV_ERROR_LOADING_FAILED);
    }
}
