# Tasks 023 · Dolby Vision 升级

Todoist Player 分区 `6jGPHRqmVpPf6Vqp`（负责：Dot 并行 B 线；无独立可见桌面会话，不伪造 host/thread ID）。根协调者同步任务，仓库记录真实证据；以下任何未验收不得提前勾选。

- [x] T023-01 锁定上游来源（Todoist `6jGPHVxHrGWCWcqG`）：检查上游 annotated tags 对应 40 位 commit；FEL merge、BSF、libplacebo 7.387.0 FEL API及 meson 特性确认。仅锁定**候选**来源，未完成 OHOS 实际重建。
- [ ] T023-02 移植新版 mpv/libplacebo 以及 OHCodec、双 decoder/mapper、窗口、SMB/音频生命周期补丁（Todoist `6jGPHVrxvJrPXHQp`）；完成实际来源/patch SHA 与完整构建，已提交初始 port patch（28 个文件/2 手工上下文/9 上游已实现 hunk），及 libplacebo 私有 interop 补丁的候选锁与宿主 git apply 预检；phase28–31 真实恢复链仍待 A producer 联动，不能勾选完成。
- [ ] T023-03 ABI 消费预检与真实 SDK/完整八库交付（Todoist `6jGPHVv37jVXV8MG`）；候选预检实现、测试夹具已编写，真实 FFmpeg 9.1 ARM64 SDK 及 mpv 匹配交付未取得。CI 尚待验证，旧 004 锁保持不变。
- [ ] T023-04 DV 公共观测与 P5/P8/P7 MEL/FEL 回归（Todoist `6jGPHW2cvvwhQQXp`）；新增可选 VideoParams/Caps 合约及严格 v1 后缀解析、测试。V8 12 项纯解析逻辑测试通过（只做类型注解擦除测试，不替代 ArkTS 或实际会话 CI）。producer 未提供观测属性/事件、新内核、设备证据，不得标记已支持。
- [ ] T023-05 CI 与消费者交付（Todoist `6jGPHW49gfvrJJ6p`）；先分支、独立 HAR/Hypium/消费者编译，之后完整候选真实 HAP + MateTV/MatePad 测试、联合审查；无正式版本或 main 合并。

关联：[VidAll 当前 P5 历史样本](../../release/capabilities/evidence/arm64-tv-dolby-vision-profile-5.json)、[旧 no-Samba Spec021](../021-player-no-samba-core/spec.md)、[mpv migration #17932](https://github.com/mpv-player/mpv/pull/17932)。
