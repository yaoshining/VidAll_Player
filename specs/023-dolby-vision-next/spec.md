# Spec 023 · Dolby Vision P5 / P7 MEL、FEL / P8 色彩处理升级

## 范围与现状

VidAll 主应用目前集成 `c8030513816bcdef02ac1b05defd6a4647cc25c3` 的 Player；本规格的开发基线为本仓最新 main `10506921b5712e873eb1adb7f91b366be363afff`（#98 私有 SMB 流和精简无 Samba 核心）。现有 arm64 电视 P5 Vulkan 样本已证明此前构建的色彩还原，**不作为新 ABI 或 P7/P8 通过证据**。当前受控来源 mpv OHOS 0.41、FFmpeg 8.0、libplacebo 7.349.0、libdovi 3.3.0；P7 FEL 完整增强层未验收。

目标：在独立候选输入链升级 mpv 0.42.0、libplacebo 7.387.0 和 FFmpeg 9.1（A 线 producer），提供可观测的降级与增强层真实应用证据，保持现有正常播放链路。原生 HDR/Dolby Vision 显示输出是独立目标，此规格不承诺系统原生 DV 串流或认证。

## 需求

- FR-01：真实源提交由 `native/config/dolby-vision-next.lock.json` 固定。mpv v0.42.0 已包含 upstream PR #17932；libplacebo 7.387.0 包含 `pl_frame.enhancement_layer`、NLQ 和 DOVI shader 路径。现有正式来源锁及历史 004 输入保持不变，直到新完整 producer 交付独立审查并切换。
- FR-02：A 线 `ohos_ijkplayer` 提供 FFmpeg 9.1 六动态库、头文件、pkg-config、完整 manifest 和构建证据。Player 消费预检必须验证精确 producer commit、目标 ARM64 ELF、SONAME/NEEDED、文件摘要、版本头和 `CONFIG_DOVI_SPLIT_BSF`；后者只是编译证据，仍须目标运行时证实 `av_bsf_get_by_name("dovi_split")` 可用。
- FR-03：移植 OHOS Vulkan / OpenGL / software 渲染、OHCodec 终局接管/恢复、资源所有权、音频 pause/interrupt、AV 同步、seek、SMB2 私有流、网络、字幕等全部已有必要的平台补丁。上游 FEL 新增 BL、EL 双 decoder/mapper/slot，不得用旧 `vo_gpu_next.c` 整文件覆盖。资源不足时仅使用合适的可兼容基层并如实诊断，禁止无边界双硬解。
- FR-04：P5 无兼容基层时必须走正确 RPU 色彩路径；非 Vulkan 无法保障恢复时只报告受限/不可播放，不声称正确。P8.1/P8.4 独立测试 RPU 应用以及 HDR10/HLG 基层降级；P7 MEL 独立 RPU 验证；P7 FEL 必须证实 BL+EL 分离、解码、时间配对及实际 shader 合成。不能仅以容器 `el_present_flag`、解码成功、`colormatrix=dolbyvision` 或 Vulkan 状态宣称 FEL。
- FR-05：向 VidAll 公共 API 以可选 `VideoParams.dolbyVision` 传递真实观测：`profile`、`baseLayerCompatibilityId`、`rpuApplied`、`enhancementLayerPresent`、`enhancementLayerType`（MEL/FEL，仅残差信号确证）、`enhancementLayerApplied`、`outputDynamicRange`。缺失代表未知，false 只表示经实际观察未应用。当前输出协议允许 SDR/HDR10/HLG/unknown，不接受未经端到端验证的 DOLBY_VISION。
- FR-06：所有 native DV 观测必须与正在解码的媒体代及实际 Surface 代绑定。旧代、旧 Surface、切源、停止、释放后的状态不得传播；旧 HAR 或不支持的 native schema 不应触发更高能力路由，且不影响普通 VideoParams。构建能力、设备能力及媒体帧实际应用是三个不同层级。可选 `PlayerRuntimeStatus.dolbyVisionCapabilities` 仅由设备可用性证据填充。
- FR-07：正式交付必须为相互匹配的 FFmpeg6 库 + libmpv + libc++_shared 同一交接、相关公开 headers/manifest/许可证/SBOM/构建/ELF 证据，重建新 SONAME 的 HAR 及消费 HAP；不可混合旧 ABI；旧 #98 可回滚。流程继续使用 GitHub Actions 分支 iMac 非交互 CI、主线既有托管 Mac CI 或经授权的实际 CI 消费构建。本轮已获授权按 producer → Player → VidAll 顺序合并：每个当前精确提交都须通过审查、CI、实际候选 HAR 验证后才能合并；由实际合并后的主线来源重建、独立核对摘要及消费端，不能用 PR 暂存产物冒充主线交付。未通过对应设备验收前不得标注发布已验证或具备已证实的设备能力。

## 验收标准

- SC-01：候选锁与 producer 对应 SHA 一致，预检拒绝版本/ABI/摘要/路径/缺少 BSF 等错误；目标真实 SDK/完整八库报告与实际链接和安装证据一致。合成测试夹具仅验证拒绝/解析逻辑。
- SC-02：P5/P8.1/P8.4、P7 MEL、P7 FEL 至少各独立一份受控合法样本，在 MateTV 和 MatePad 分别验证出帧、颜色、输出范围和源/实际诊断。P7 FEL 同样本 A/B 默认合成与 `--vf=format=enhancement-layer=no` 图像差异可复现，并能观察 EL/Timestamp pairing、NLQ residual 与实际合成；MEL 不是 FEL。未知/降级不可冒充完整支持。
- SC-03：非 Vulkan、无匹配 EL、双 decoder 资源不足、硬解失败回退、切源/seek、快速重开和释放、后台恢复、SMB/WebDAV、HTTP/TLS/HLS、音频暂停/焦点、字幕，以及原 SDR/HDR10/HLG 回归。高码率 4K 连续播放、首帧、掉帧、A/V sync、PSS、资源释放符合已有基线或明确量化差异。不得以下降既有基线/门禁换取简化。
- SC-04：Host 自动化、ArkTS/Hvigor CI、独立消费者、真实 ARM64 真机证据分开记录。无目标证据能力状态保持“待验证/暂缓”，历史证据不得迁移为新构建已通过。

## 独立运行时观察补齐（正式主线基线后的候选）

现行已交付原生仅生产 hw1，未生产 dv1，故公开 DV 运行时字段即使真实渲染也缺失。新增第 17 个独立 `mpv-v0.42.0-current-dv-output-snapshot.patch` 与 `mpv_host_dv_output_snapshot_v1` 56B 只读版本化接口，共用既有 session/load/Surface/VO epoch 与实际 NativeWindow/admission，不依赖硬件观测正值。单一实际源 mix + 有效渲染 + 成功 swapchain submit 后，才记录实际 reshape/FEL dispatch、当前附着 EL、确定无活动 residual 及实际 GPU 目标信号；不从文件标签或日志推断。未知、旧代及混合源不确认；profile/compatibility 没有实际帧字段则缺失，当前无 residual 不代表整个源 MEL。GPU 输出 SDR/PQ+BT.2020/HLG+BT.2020 不等于面板实际 HDR/Dolby Vision。保持旧 schema/hw1、现有 UI 文案/图标与渲染质量策略。该修复不含 #104 色度交错实验。

当前精确候选宿主源应用与真实函数提取/线协议测试已通过；旧 16 补丁 SDK 不具备此快照，须被独立消费门禁拒绝。新的 A 真正 ARM64 17 补丁 SDK/ELF/头文件、B 实际 HAR、C 实际 HAP 与双设备验收均分别待完成，勿标注真实运行已通过。

本次独立 #107 已取得基于正式 TLS master 的真实 A 候选 ed51fdc56c7301ddbf481a740c03b9a1f8f6da65 / run 52458839260 / artifact 18120061306（manifest 501d521275b9ebfcd8fdc231f4a242a9869ae1378b8e1059fc18d1223e5e52b5），ARM64 新 17 补丁、64+6+2 旧 ABI、新 DV 56B 头与唯一 export、TLS、重新下载均通过；其余七库与正式基线一致。B 固定实际候选并独立核验，真实 HAR/C 消费/实机与当次审查仍待，不混入 packed，不合并安装。
