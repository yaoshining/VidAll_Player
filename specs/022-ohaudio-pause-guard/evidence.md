# 调用归属与验证记录

- 交付 `libmpv.so` SHA-256 `4e35bcc57b47745e7b94b8912b6ba2cbde50cb055c6a38afb38c3ca6e3e67ee2` 是当前八库唯一导入 `OH_AudioRenderer_Pause` 的库。Player 桥仅对 mpv 设置 `pause` 属性；FFmpeg 不是调用方。
- 从上游 mpv `6edeee00a07b9b76f197aa71eee3d029fb090de4` 和历史 Phase30 生产补丁还原 `audio/out/ao_ohaudio.c`，摘要 `169a4481e56375e62d954f4b11a9d99017fb0cfac78eea05fb11a21656af63de`。两个位置均无条件 Pause：`reset()` 和 `set_pause(true)`。SDK 枚举 `AUDIOSTREAM_STATE_PAUSED = 5`、`RUNNING = 2`。
- seek 经 `player/playloop.c` → `clear_audio_output_buffers` → `ao_reset` → `ao_ohaudio.reset`；切源清缓冲也可到达该重置。显式 Pause 及 mpv 内部缓存暂停经 `update_internal_pause_state` → `ao_set_paused` → `set_pause(true)`。既有设备日志未附调用栈，不把全部 15 次强行归为单一调用点。
- `run-audio-pause-candidate.sh` 先校验交付源锁，旧实现的暂停后重置触发严格平台替身的拒绝；应用 0016 后，两处仅在 RUNNING Pause；查询失败不发 Pause，真实 Pause 失败不吞掉，不新增自动重试。宿主 ASan/UBSan 与音频控制、关闭和时钟回归通过。
- 修复候选不在现行 mpv 生产源锁内；未取得完整冻结 mpv 构建输入，不把 iMac 重新封装的现行 ELF 称为音频修复包。
