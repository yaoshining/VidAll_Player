# 任务清单

负责会话：[修复 MPV SMB 原生流崩溃](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a) · thread ID `35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a` · host ID `5ae63ca2-2705-4742-bbb1-24735aca93cf` · 归属日期 2026-12-17。

Todoist「Player」分区待同步：`Spec 021 · Player 接入无 Samba 核心`。上次 Todoist 浏览器需要用户处理通知权限；Pomodoist 为不同服务，不替代 Todoist。

- [x] T001 核验生产者归档及成员校验，确认并记录范围。
- [x] T002 锁定生产者 388 项成员；确认旧初始化在无资源时失败、修复后通过。移除 Samba 启动资源并核对私有 SMB ABI、原八库导出与新版 FFmpeg 版本化导入（FR-01–03）。
- [ ] T003 通过宿主、ELF、本机构建和 iMac 独立消费，下载固定 SHA 的 HAR（SC-01）。
- [ ] T004 VidAll 使用新版 HAR 完成 MatePad Air 复验并回传 HAP 体积（SC-02）。
