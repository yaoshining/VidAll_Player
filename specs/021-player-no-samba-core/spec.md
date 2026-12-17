# Spec 021 · Player 接入无 Samba 核心

- FR-01：消费 `ohos_ijkplayer` 已交付的 ARM64 八库，新版 FFmpeg 禁用 libsmbclient，保留 GnuTLS 与 HTTP / HTTPS / TLS / HLS；原样复用 libmpv 与固定 C++ 运行库。
- FR-02：Player 初始化不再读取、创建或配置 `smb.conf`；保持公开初始化参数、幂等/冲突行为、终局和宿主恢复监控语义。
- FR-03：保留 Spec 020 的私有 SMB 回调、MediaSource 和 VidAll 独立 SMB HTTP 代理；不改音频 Pause，也不在本仓重建 FFmpeg。
- SC-01：独立锁定完整交付、检查许可证和 ELF/版本段，运行回归并由 iMac CI 构建同源 HAR、独立消费及 Hypium 编译。
- SC-02：VidAll 消费侧验证 HTTPS/TLS（包括 WebDAV、证书），SMB 4K MKV 快重开、原位 seek、HLS、OHCodec 硬解及最终 HAP 尺寸；未验证项不得从宿主或旧核心证据推断。
