# 任务清单

负责会话：[等待任务安排](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a) · thread ID `35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a` · host ID `5ae63ca2-2705-4742-bbb1-24735aca93cf` · 归属日期 2026-12-17。

Todoist「Player」分区待同步：`Spec 020 · MPV SMB 只读流`。浏览器通知权限提示要求用户接管，尚未读取分区/任务或创建条目。

- [x] T001 核查原路由、mpv 导出、CI 与 FFmpeg 边界；分支已重命名。
- [x] T002 C++ 回归通过 ASan/UBSan：解析、票据脱敏、读取、seek、取消和并发回收；同版本 libsmb2 + 本机真实 SMB2 测试通过匿名、认证、错误凭据和无响应连接取消（FR-01–03）。
- [ ] T003 集成私有 libsmb2 动态库；本地 DevEco 26 已构建，核验固定核心、ARM64 十库与私有 ABI；iMac 分支 CI 和独立消费仍待验证（SC-01）。
- [ ] T004 交接固定 SHA 的 CI HAR，VidAll 在 MatePad Air / NAS 验证（SC-02）。
