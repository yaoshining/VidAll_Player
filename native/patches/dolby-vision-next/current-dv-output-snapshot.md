# 真实当前 Dolby Vision 渲染观察

先前 native 仅输出 hw1，而 ArkTS 已接受 dv1，导致真实 Vulkan reshape/FEL submit 后 DV runtime 始终缺失。新增独立版本化 read-only 快照 ABI，沿用实际 source frame admission、load/session/Surface 与 VO epoch、NativeWindow ID 绑定；单一实际 mix、成功渲染并成功 swapchain submit 后发布，未知、多帧、未渲染、提交失败及旧代不可确认。与 hardware output 状态共锁但不依赖 hardware 正值，保持硬解判别合同。

记录成功源帧 reshape/FEL NLQ dispatch；附着 EL、NLQ 明确 inactive（无实际 FEL 合成）；不推断无附着等于源无 EL，不把 inactive 一帧推断为整个源 MEL。Profile/compatibility 未被正确传到 GPU 帧 ABI 时保持缺失。实际渲染目标 SDR/PQ+BT.2020/HLG+BT.2020 仅表示成功 GPU 提交的信号，不是面板真实显示或原生 Dolby Vision。旧 HAR/SDK 保持 unknown，无日志解析，无画质/渲染/同步变化。

B 每次 videoParams 输出完整快照，含 dv1 与 hw1；切源、seek、Surface 旧代与未知必须清除。保留 UI 现有文字/图标，消费方不从配置、日志或容器标签推断已应用。

宿主实际源提取覆盖新 ABI、单一帧/未知混合、帧残余、迟到旧代、seek/Surface/Load 与 wire parser；A 实际 ARM64 与独立 B ABI/消费验收，以及 C 目标设备证明另行执行。当前候选保留已合入正式主线的 FEL packed 色度优化；本次不修改其算法。
