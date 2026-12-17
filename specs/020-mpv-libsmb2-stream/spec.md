# Spec 020 · MPV SMB 只读流

**现象**：MatePad Air LRT-W30（API 26）同文件重开 NAS 4K HEVC 多轨 MKV，旧路径经 FFmpeg libsmbclient 进入 Samba/tevent/talloc，在 opener 线程 abort。

- **FR-01**：保留公开 MediaSource 契约。SMB 支持匿名、Basic Authorization（优先）、URI userinfo、端口与 UTF-8/百分号编码文件路径；HTTP(S) 的 userinfo 禁令不变。
- **FR-02**：顶层 SMB 只通过注册的 vidallsmb 私有协议处理；失败不退回原 SMB URI。交给 mpv 的地址仅含本次播放标识，不含主机、路径或凭据。ffprobe/AVPlayer 代理和已封存的 FFmpeg 不改。
- **FR-03**：独立流拥有独立连接和文件。重开、切集、停止及释放必须取消旧流；取消回调不阻塞。seek 无网络往返，顺序读取复用有界分块，错误与 EOF 分开。
- **SC-01**：宿主测试覆盖解析、脱敏、回调、取消、失败回收、并发与快速重开；CI 从同一提交构建 HAR 并验证独立消费。
- **SC-02**：VidAll 在 MatePad Air 重开同文件、切集、反复拖拽、停止/断网恢复；80–100Mbps 4K 多轨 MKV 无原生崩溃，记录首帧、seek、播放连续性及资源趋势。宿主/CI 结果不能替代该验收。
