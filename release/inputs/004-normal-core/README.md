# ARM64 Normal Core：无 Samba 交付

本目录以 `ohos_ijkplayer` 生产者提交 `c26d9c08b1c30618df7a5af30dfc757f1d83e8f6` 的 ARM64 本地交叉构建归档为来源。归档 SHA-256：`3b18bb5f0569f8e86dea36fe27b5145f04b073e729ddbe9e0c0973a79cc782ea`。本说明是 Player 新增文件；其他文件与生产者归档原样一致。

- [manifest.json](manifest.json) 与 [SHA256SUMS](SHA256SUMS) 覆盖八库、开发头、来源与许可证；[SBOM](provenance/sbom.json) 和[许可证索引](licenses/index.json)区分保留的 mpv 与本次 FFmpeg/TLS 来源。
- [来源锁](provenance/source-lock.json)、[恢复 SDK 清单](provenance/ffmpeg-recovery-sdk.json)及[ABI 比较](provenance/ffmpeg-recovery-compatibility.json)描述本次六库。`normal-compile-binding.json` 只适用于逐字节复用的 `libmpv.so`，不描述新版 FFmpeg 编译。旧运行库固定绑定及 Samba 字符表证据可查 Player 提交 `6613080a8449a4bc61e4c345b96a455dd5e914ce`；不作为新交付证据。
- 不存在 `smb.conf` 或 Samba 启动依赖。`ohcodec_smb_runtime_configure_v1@@LIBAVFORMAT_62` 仅作为上游无操作 ABI 保留，Player 不导入。MPV 使用私有 `vidallsmb://` 流；VidAll 自己的 SMB HTTP 代理不变。GnuTLS、HTTP / HTTPS / TLS / HLS 的编译配置仍在；静态核验不替代目标设备播放验收。
- `python3 -B scripts/audit/normal-core-verify.py` 核验冻结字节、配置、版本化导入/导出、许可证和依赖；可加 `--source-archive <归档>` 核对原始归档。历史 mpv 派生输入锁移至 `release/inputs/phase30-host-recovery/`，与现行 FFmpeg 分开。正式 HAR 仅由 Player GitHub Actions 构建。
