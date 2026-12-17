# 任务清单

负责会话：[等待任务安排](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a) · thread ID `35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a` · host ID `5ae63ca2-2705-4742-bbb1-24735aca93cf` · 归属日期 2026-12-17。

Todoist「Player」分区待同步：`Spec 020 · MPV SMB 只读流`。浏览器通知权限提示要求用户接管，尚未读取分区/任务或创建条目。

- [x] T001 核查原路由、mpv 导出、CI 与 FFmpeg 边界；分支已重命名。
- [x] T002 C++ 回归通过 ASan/UBSan：解析、票据脱敏、读取、seek、取消和并发回收；同版本 libsmb2 + 本机真实 SMB2 测试通过匿名、认证、错误凭据和无响应连接取消（FR-01–03）。
- [x] T003 [GitHub Actions #49988270812](https://github.com/yaoshining/VidAll_Player/actions/runs/49988270812) 由自托管 `yaoshiningdeiMac` 构建 `6613080a8449a4bc61e4c345b96a455dd5e914ce`；固定核心/私有 ABI、独立消费与 Hypium 编译通过（未执行设备用例）。
- [ ] T004 [CI HAR](https://github.com/yaoshining/VidAll_Player/actions/runs/49988270812/artifacts/17086645381) 已交接 VidAll；SHA-256 `3ba144eda8715e494df91739b934d7c3c2cd93796b31c5e3700c8500e49685b7`。据 [VidAll 真机回执](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/8e184566-c8be-4c68-85c5-800ada5d8dd5)，零代码改动集成后，MatePad Air LRT-W30（API 26）真实 NAS 4K HEVC 多轨 MKV 正常播放且字幕正常；同文件快重开 5/5、3 组往复 seek、切集、开流中取消后重开通过。同 PID 日志见 `vidallsmb://` 27 次，`libsmbclient` / `SIGABRT` / `Bad talloc magic value` 均为 0，FaultLogger 无崩溃或卡死。原崩溃场景通过；回执未覆盖主动断网恢复和资源趋势，SC-02 不整体勾选。另有 `Illegal state:5` 15 次，不在本次修复范围。
