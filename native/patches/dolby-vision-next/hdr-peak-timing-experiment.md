# 仅限候选实验：延迟峰值检测 A/B

实验保持 V2 SDK、libmpv/libplacebo 源补丁清单和运行库不变。可选 `PlayerOptions.hdrPeakTiming` 在新会话 initialize 前固定；默认省略或使用 `same-frame` 均保持上游默认行为。仅 Vulkan 后端显式 `delayed` 设置 `allow-delayed-peak-detect=yes`；若选项被拒绝或明确关闭峰值检测则失败。会话中不切换此选项；沿用既有色调映射、RPU/EL 处理、同步、丢帧与峰值计算策略。

上游允许峰值检测结果最多延迟一个**已处理帧**，有源 PTS 间隔时实际可能超过一个源帧。硬切换可能闪烁，因此仅用于显式实验，不声称画质等价或输出原生 Dolby Vision。使用同一 V2 SDK、分别创建全新 same-frame/delayed 会话、固定素材/设置，每模式预热后三次重复（P5、匹配 P8.1/HDR10 4K60、场景切换、单帧闪光、渐变）。输出不同有效 PTS 的 GPU submit 数、原始解码/VO 次数、真实 EOF、峰值 read/skip/force 汇总和各阶段墙钟耗时。性能目标为 >=57 distinct GPU submits/s 且无新增错误，不代表物理呈现。

若可使用校准或离屏采集，须另测逐 PTS HDR 亮度/图像差异；否则画质及物理输出未验证。汇总计数和源码提取的 I/O/metadata 测试均不能证明逐帧显示保真度。保留 P7 MEL/FEL 及普通 EOF 回归。默认行为不变；不将此实验默认开启。
