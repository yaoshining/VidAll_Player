# P7 配对与渲染观测候选

设备首轮短 P7 仅观察到 6 个唯一 BL Surface 进度点，尚不足以归因。mpv v0.42.0 的 `MP_ENHANCEMENT_PAIR_QUEUE_MAX=8`。BL/EL wrapper 重建前设置额外帧提示；`vd_lavc` 仅把它加进固定 AVHWFrames 池，OHCodec 的 AD_HOC/HW_DEVICE_CTX 路径不证明平台提供额外八个 buffer。未见首个 EL 时，即使积满八个 BL 也会保留等待。已有 EL 后才可在 BL 队列满时回退；明确 EL EOF/EL 更晚也允许回退，旧 EL 丢弃。不根据六次 Surface acquire 推断队列深度或修改阈值。

本次候选仅增加可验证观察，不改变配对/解码/GLSL 运算策略：
- `DV_PAIR` 按几何计数、首次等待、满队列等待、首次匹配后等待、EOF/重置/销毁输出匿名累计。含匹配、实际附着、解析 DV metadata、NLQ 请求、过时 EL、各回退原因、BL/EL 队列长度/峰值和 EOF 状态。匹配不是 EL 合成。
- `DV_RENDER` 只在 libplacebo 成功 shader dispatch 回调包含明确 reshape 或 NLQ 标记、整体 render 成功且 swapchain submit 成功后累加。缓存、混帧、未观察到 dispatch 均不作否定推断。target_transfer 仅配置的渲染目标，不是电视面板实际 EOTF，更不是原生 Dolby Vision 输出。无路径、片名、PTS 或每帧输出。
- 宿主测试复用真实纯 C 配对决策，穷举旧决策等价并测试六个未配对 BL、满队列、晚到 EL、EOF、fallback、错误和重复 GPU 事件；不是目标设备/实际 GPU 验收。

A 负责 FFmpeg EOS/输出等待的独立修复。先以合法10秒/240帧 MEL/FEL 合成资产实测新完整候选，需要实际 BL/EL 配对与 EOF 进度、MEL reshape、FEL NLQ dispatch、非 FEL 不得出现 NLQ、seek/stop/release 正确；非 GPU 路径仍视作未确认，不能因没有日志宣称 FE​​L 不支持。不得直接降低既有恢复门禁，对照未改策略和新 EOS 真实行为后才考虑队列策略修改。
