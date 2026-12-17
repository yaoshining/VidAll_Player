# 任务清单

负责会话：[修复 MPV SMB 原生流崩溃](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a) · thread ID `35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a` · host ID `5ae63ca2-2705-4742-bbb1-24735aca93cf` · 归属日期 2026-12-17。

Todoist「Player」分区待同步：`Spec 021 · Player 接入无 Samba 核心`。上次 Todoist 浏览器需要用户处理通知权限；Pomodoist 为不同服务，不替代 Todoist。

- [x] T001 核验生产者归档及成员校验，确认并记录范围。
- [x] T002 锁定生产者 388 项成员；确认旧初始化在无资源时失败、修复后通过。移除 Samba 启动资源并核对私有 SMB ABI、原八库导出与新版 FFmpeg 版本化导入（FR-01–03）。
- [x] T003 97 项统一宿主检查、14 项 CTest、相关合同套件、ELF、本机构建均通过；[iMac CI #49995532213](https://github.com/yaoshining/VidAll_Player/actions/runs/49995532213) 在 `yaoshiningdeiMac` 构建 `29a905d993c59d67bfc89009c4c3b10314d9fc57` 并通过独立消费和 Hypium 编译。[正式 HAR](https://github.com/yaoshining/VidAll_Player/actions/runs/49995532213/artifacts/17088358403) SHA-256 `283b5c081c4736aa7e1b02f6cc1afe964e3c88fd5b94745f89d5aaa73f72e4b3`；HAR 22,447,736 → 18,608,113 B；`libavformat.so.62` 19,264,304 → 5,977,752 B（SC-01）。
- [ ] T004 正式 HAR 已交接 [VidAll 会话](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/8e184566-c8be-4c68-85c5-800ada5d8dd5)；MatePad Air LRT-W30（API 26）回执：VidAll 零代码改动；HAP 106,659,888 → 93,263,052 B（减少 13,396,836 B / 12.56%），包内 `libavformat.so.62` 为 5,977,752 B，SHA-256 与锁一致。冷启动未见 `RUNTIME_RESOURCE_FAILED`；真实 NAS 4K HEVC 多轨 MKV 经 `vidallsmb://`、OHCodec 硬解，快重开 3/3、2 组往复拖拽及切音轨显控通过，未见 Samba、异常终止、崩溃或卡死。真实 HTTPS/TLS/WebDAV 因无可用源未测，HLS 未有单独回执，SC-02 不整体勾选。
