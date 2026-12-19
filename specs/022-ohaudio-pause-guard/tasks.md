# 任务清单

负责会话：[修复 MPV SMB 原生流崩溃](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a) · thread ID `35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a` · host ID `5ae63ca2-2705-4742-bbb1-24735aca93cf` · 归属日期 2026-12-17。

Todoist「Player」分区待同步：`Spec 022 · OHAudio Pause 状态守卫`；此前 Todoist 浏览器等待用户处理通知权限。

- [x] T001 核对交付 ELF，确认两个无守卫调用，旧源码回归复现 `reset` 重复向 PAUSED 提交 Pause。
- [x] T002 候选补丁及红/绿回归通过；回归覆盖非运行态、查询/平台失败、Resume、Flush、时钟和退休关闭链路。
- [ ] T003 用完整锁定的 mpv 依赖重建并输出包含修复的新 HAR：历史 Phase30 A 封存路径、旧构建目录及历史 artifact 均不可用。未替换现行 `libmpv.so`，继续使用 Spec 021 已验瘦身 HAR。
- [x] T004 [Player PR #97](https://github.com/yaoshining/VidAll_Player/pull/97) 已创建，未合并，head `a42ee0c61279b2398b4bfbd6e26513d1d253ae2a`；[iMac 分支 CI](https://github.com/yaoshining/VidAll_Player/actions/runs/50000688026) 宿主候选及旧核心封装通过，未交付音频修复版。
- [ ] T005 MatePad 音频压力回归须在 T003 之后；不能以旧核心封装代验。
