# Spec 022 · OHAudio Pause 状态守卫

- FR-01：交付 `libmpv.so` 的 `ao_ohaudio` 适配层只在 renderer 为 `RUNNING` 时发出平台 Pause；已暂停、未开始、已停止或已释放时安全跳过，状态查询失败时不得盲调。
- FR-02：保留恢复代锁、Flush、时钟重置、恢复 Start、Stop 与销毁流程；不改变 ArkTS 暂停/seek 命令和公开 API，不改变 FFmpeg 或 SMB。
- SC-01：在与封存 ELF 绑定的旧源码上复现 `set_pause(true) → reset` 重复 Pause；新源码候选通过线程/时钟/停流/错误分支回归。
- SC-02：仅在完整锁定构建后，用新 ELF 重打 iMac CI HAR；MatePad Air 复测同文件快速重开、暂停态及播放态 seek、切音轨、暂停恢复和释放，核对目标 hilog 无本场景重复 Pause。模拟器或宿主不得代替设备证据。
