# 实现计划

- ArkTS 继续解析 Basic，SMB 不转发 HTTP 头；仅 SMB 允许 userinfo，其他协议不放宽。原生再次校验并把 URI 与凭据保存在单次加载票据内。mpv 仅看到 vidallsmb 地址；不要求 VidAll 改代码。
- 每个流由 mpv 关闭回调释放；会话在切源、停止、销毁前撤销票据，也覆盖 mpv 尚未安装 cancel_fn 的 open 阶段。连接、读和关闭使用 libsmb2 异步 API 与短间隔 poll，超时或撤销只在 I/O 线程销毁 context。seek 仅调整位置。主机名解析隔离于有界数量的 DNS 工作线程；它们不持有会话、凭据或 SMB 连接。
- libsmb2 来源锁定，作为独立 LGPL 动态库打入 ARM64 HAR，不覆盖消费者原有 libsmb2。保持固定八库来源与原字节审计，额外核查本次 SMB 库编译输出与消费字节。
- **宪章检查**：不改界面或权限；使用现有 NAPI 实例执行器和 SDK 支持的 POSIX API。凭据不经 mpv/日志。x86_64 仍按现有不支持 MPV 的策略。API 15/19/22 设备实测未完成，不能用 API 26 代替。
- 范围外：FFmpeg libsmbclient 精简由 ohos_ijkplayer 负责；本轮不重建 FFmpeg。音频状态告警先评估，不随 SMB 一起改封存核心。
