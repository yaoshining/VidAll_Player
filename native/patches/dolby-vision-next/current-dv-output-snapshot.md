# 真实当前 Dolby Vision 渲染观察

先前 native 仅输出 hw1，而 ArkTS 已接受 dv1，导致真实 Vulkan reshape/FEL submit 后 DV runtime 始终缺失。新增独立版本化 read-only 快照 ABI，沿用实际 source frame admission、load/session/Surface 与 VO epoch、NativeWindow ID 绑定；单一实际 mix、成功渲染并成功 swapchain submit 后发布，未知、多帧、未渲染、提交失败及旧代不可确认。与 hardware output 状态共锁但不依赖 hardware 正值，保持硬解判别合同。

记录成功源帧 reshape/FEL NLQ dispatch；附着 EL、NLQ 明确 inactive（无实际 FEL 合成）；不推断无附着等于源无 EL，不把 inactive 一帧推断为整个源 MEL。Profile/compatibility 未被正确传到 GPU 帧 ABI 时保持缺失。实际渲染目标 SDR/PQ+BT.2020/HLG+BT.2020 仅表示成功 GPU 提交的信号，不是面板真实显示或原生 Dolby Vision。旧 HAR/SDK 保持 unknown，无日志解析，无画质/渲染/同步变化。

B 每次 videoParams 输出完整快照，含 dv1 与 hw1；切源、seek、Surface 旧代与未知必须清除。保留 UI 现有文字/图标，消费方不从配置、日志或容器标签推断已应用。

宿主实际源提取覆盖新 ABI、单一帧/未知混合、帧残余、迟到旧代、seek/Surface/Load 与 wire parser；A 实际 ARM64 与独立 B ABI/消费验收，以及 C 目标设备证明另行执行。当前候选保留已合入正式主线的 FEL packed 色度优化；本次不修改其算法。

## 当前主线验证记录（2026-12-29）

- 基线 `596afdc1bbc248fd683f73d88ef4d4777887339e` 是候选 `9c93ef9ce234df8cd08e8a0ca09471df8f8b85ac` 的祖先，保留正式 packed 色度优化。对当前基线的实际差异不包含 packed 算法重改。
- [A #25 ARM64 候选产物](https://github.com/yaoshining/ohos_ijkplayer/actions/runs/52480812476/artifacts/18129141519) 对应 `3968d73bf078809e65ac3051a1e9c75507587bfc`；已核对八库及独立 ABI，带版本化观察导出，不代表屏幕输出。
- [B 独立宿主门禁](https://github.com/yaoshining/VidAll_Player/actions/runs/52492005991) 对应上述 B 候选源树 `1b1112891e222f55074ad6b98caa69b9a1a21199`，真实 C/C++ 正负例及变异防护通过；此门禁明确 `formalArtifactAllowed=false`，不能代替 DevEco26 HAR 和独立消费方验证。
- [上一轮 DevEco26](https://github.com/yaoshining/VidAll_Player/actions/runs/52484086394) 因 PR 事件中的 base 与实际合并检出父关系不匹配，在编译前关闭门禁。完整当前基线 DevEco26、HAR、应用正式交付及设备证据仍待验。保留原来源门禁，不以旧 HAR 或宿主通过替代目标验证。

- 2026-12-29 正式 FFmpeg master `ad15662a23fd43218192e39231642d495af9e7ba` / [run 52524089510, artifact 18147606156](https://github.com/yaoshining/ohos_ijkplayer/actions/runs/52524089510/artifacts/18147606156) 已实际核对 ZIP/manifest 与先前候选的八库逐字节一致。HAR 组合快照显式校验两个实际观测代：同一次 videoParams 若两个已确认 native 快照的 VO epoch 不一致，则整体降级 unknown；未取得 HW 正值时仍可接受独立有效 DV 证据。源提取回归覆盖跨代双向错配、重新同代、HW pending 与 policy-disabled，非真实设备验收。
