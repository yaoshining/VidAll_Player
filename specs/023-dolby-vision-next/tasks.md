# Tasks 023 · Dolby Vision 升级

Todoist Player 分区 `6jGPHRqmVpPf6Vqp`（负责：Dot 并行 B 线；无独立可见桌面会话，不伪造 host/thread ID）。根协调者同步任务，仓库记录真实证据；以下任何未验收不得提前勾选。

- [x] T023-01 锁定上游来源（Todoist `6jGPHVxHrGWCWcqG`）：检查上游 annotated tags 对应 40 位 commit；FEL merge、BSF、libplacebo 7.387.0 FEL API及 meson 特性确认。仅锁定**候选**来源，未完成 OHOS 实际重建。
- [ ] T023-02 移植新版 mpv/libplacebo 以及 OHCodec、双 decoder/mapper、窗口、SMB/音频生命周期补丁（Todoist `6jGPHVrxvJrPXHQp`）；完成实际来源/patch SHA 与完整构建，已提交初始 port patch（28 个文件/2 手工上下文/9 上游已实现 hunk），及 libplacebo 私有 interop 补丁的候选锁与宿主 git apply 预检；phase28–31 恢复链已进入累计 ARM64 候选并通过宿主及独立 64+6+2 ABI 核对；CodeRabbit 确认多帧预排队证明缺陷，已修复源码并通过宿主，已取得修正后 producer 主线构建，当前独立 ABI 实物门禁待验证。
- [ ] T023-03 ABI 消费预检与真实 SDK/完整八库交付（Todoist `6jGPHVv37jVXV8MG`）；前一累计候选已取得真实 A master `042d8406dd05d6455e18422b828b544b08c9411b` / artifact `18071925964`（manifest `4a1a9e305d8d576c493dc61d45457437533656985e20c3e87f3e1ab82eff974d`），ARM64 重建和独立 8 ELF/16 补丁/64+6+2 ABI 门禁通过（run `52349027807`）；本轮修正已重新绑定真实 A master `218ab6ec5d3a690edef9192786b01c98bbea0d44`、artifact `18078610238`、manifest `0673a5660176b95f64a50280daeea71e60d7172402193b578c660b398c0a5aa6`（A 实物构建及重新下载核验通过）；当前 B 独立实物门禁待验证，不复用旧 SDK。旧 004 锁不变，正式交付尚未完成。
- [ ] T023-04 DV 公共观测与 P5/P8/P7 MEL/FEL 回归（Todoist `6jGPHW2cvvwhQQXp`）；新增可选 VideoParams/Caps 合约及严格 v1 后缀解析、测试。V8 12 项纯解析逻辑测试通过（只做类型注解擦除测试，不替代 ArkTS 或实际会话 CI）。真实独立候选已验证 P5/P8.1、P7 MEL/FEL 24fps 路径，Pad MEL 经跳过未使用上传显著改善，FEL 纹理复用实测达约18fps（仍未完整输出24fps）；最终累计版及 P8.4、交付设备回归尚未验收，不能勾选完成。
- [ ] T023-05 CI 与消费者交付（Todoist `6jGPHW49gfvrJJ6p`）；先分支、独立 HAR/Hypium/消费者编译，之后完整候选真实 HAP + MateTV/MatePad 测试、联合审查；此前精确 B 候选 `e144edd0` 暂存 HAR 与独立消费者 run `52350174436` 已通过；本轮 CR 修复后须重建，候选审查/CI/实际暂存 HAR 通过后按授权顺序合并，再以实际主线来源构建 HAR，最终 HAP 和双端设备验收未完成。

关联：[VidAll 当前 P5 历史样本](../../release/capabilities/evidence/arm64-tv-dolby-vision-profile-5.json)、[旧 no-Samba Spec021](../021-player-no-samba-core/spec.md)、[mpv migration #17932](https://github.com/mpv-player/mpv/pull/17932)。

## 独立修复：运行时信息生产链（PR #107）
- [x] 确认正式 B main native 未生产 dv1，而消费者已支持；实现第 17 源补丁与 56B 只读 v1 API、同代有效提交和完整 wire 源码回归。精确代码提交 ea6a0c7a，宿主 source CI 52456564518 通过；旧 producer ABI gate 正确拒绝。无源标签/日志/面板猜测。
- [ ] A 从正式 TLS master 独立真实 ARM64 17 补丁构建，保持原 64+6+2、TLS、HAL、链接与诊断；新增唯一 DV API/头/manifest 并下载后复核。
- [ ] B 实际新版 SDK 独立消费、真实 HAR/独立消费者、当前审查；C 实际消费 HAP 及另行授权双端验证。切源/seek/重开、真实 MPV Vulkan/不支持 AVPlayer 或未知降级，不混入 #104、不改变 UI 标签/图标。设备 runtime/proof 尚未确认。

本次独立 #107 已取得基于正式 TLS master 的真实 A 候选 ed51fdc56c7301ddbf481a740c03b9a1f8f6da65 / run 52458839260 / artifact 18120061306（manifest 501d521275b9ebfcd8fdc231f4a242a9869ae1378b8e1059fc18d1223e5e52b5），ARM64 新 17 补丁、64+6+2 旧 ABI、新 DV 56B 头与唯一 export、TLS、重新下载均通过；其余七库与正式基线一致。B 固定实际候选并独立核验，真实 HAR/C 消费/实机与当次审查仍待，不混入 packed，不合并安装。
