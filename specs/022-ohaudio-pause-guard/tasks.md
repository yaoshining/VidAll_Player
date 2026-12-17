# 任务清单

负责会话：[修复 MPV SMB 原生流崩溃](t3-thread://v2/5ae63ca2-2705-4742-bbb1-24735aca93cf/35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a) · thread ID `35ba9bc2-61d7-4a80-873a-a3d4aefb8b4a` · host ID `5ae63ca2-2705-4742-bbb1-24735aca93cf` · 归属日期 2026-12-17。

Todoist「Player」分区待同步：`Spec 022 · OHAudio Pause 状态守卫`；此前 Todoist 浏览器等待用户处理通知权限。

- [x] T001 核对交付 ELF，确认两个无守卫调用，旧源码回归复现 `reset` 重复向 PAUSED 提交 Pause。
- [x] T002 候选补丁及红/绿回归通过；回归覆盖非运行态、查询/平台失败、Resume、Flush、时钟和退休关闭链路。
- [ ] T003 用完整锁定的 mpv 依赖重建并输出包含修复的新 HAR：当前历史 Phase30 A 封存路径和旧构建目录不可用，iMac 未配置封存输入变量。未替换现行 `libmpv.so`。
- [ ] T004 整理中文 Player PR，不合并；MatePad 上的修复版压力回归须在 T003 之后。
