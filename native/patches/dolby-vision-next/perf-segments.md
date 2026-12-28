# 4K60 第二阶段：默认关闭的实际渲染边界诊断

## 已证实的瓶颈

同一合法合成 3840×2160 60fps HEVC Main10 BL、相同 600 视频包与 938 DTS 包，P8.1 带 RPU、HDR10 无 RPU/EL，均用 OHCodec + Vulkan gpu-next PQ；两者 A/B 实际 decode/delivery 600、真实 EOF 无故障。HDR10 599 VO attempts、135 pre-draw drops、464 相邻不同有效 GPU submit；P8.1 600 attempts、232 drops、368 submits。平均 draw 分别 18.37/24.26ms，render 1.98/15.70ms；P8.1 reshape 旧聚合样本均值 10.99ms（可能包含融合 shader 且可能复用上一样本）。实际 P5-60 两次约 41–43/s，同样解码约60/s、VO 在 draw 前明确丢帧。P7 MEL/FEL 240/240、普通 P8.1 EOF 修复实机均通过。

因此普通 HDR10 也低于60，DV 追加压力，但不能把整个差值归因于 RPU。旧版本 display estimate 未做同窗实际帧计数，不能拿来作对照。新 libplacebo Vulkan swapchain 有条件使用每个图像的 present fence；设备现有日志并未确认 maintenance1，不能假定分支执行。现有 V1 draw 包括 swapchain 获取及多个 CPU/GPU 交叠调用；flip 时间低不能排除 start-frame 阻塞。

## V2 精确分段

仍仅 `PlayerOptions.perfObservation: true` 创建的会话开启，正式默认关闭、不改设置。每次 draw 显式建立仅当前 VO 线程有效的 libplacebo scope；正常/提前返回恢复前一 scope，GPU callback/其它线程不持有引用。无逐帧新日志，无媒体 ID/URI/路径或图像内容。V1 保留；V2 同时在 V1 128 valid-submit checkpoint/reset/destroy 汇总，即使最终没有有效提交，只要尝试 start 也保留 reset/destroy 证据。

* `VIDALL_PERF_V2 stage=vo-draw-segments`：实际 options update、queue push/reset、target hint、swap start、target/OSD、queue update、source overlay/hooks、metadata/锁、其嵌套 metadata_get、GPU flush 的 CPU 墙钟。不是穷尽 draw 每个指令；普通早期 PTS 检查等仍可能在外。metadata_get 嵌套 metadata，不相加。
* `lp-vulkan`：实际成功获取图像次数、其中 maintenance feature 已启用次数、实际调用 per-image WaitForFences 次数、recreate attempts、末次 actual image count、配置 depth/present mode；AcquireNextImageKHR 和 WaitForFences 实际耗时。它们嵌套 swap_start，不相加；configured present mode 非面板反馈。无成功 acquire 时 capability 不可知。
* `lp-cache`：实际 dispatch pass-cache hit/miss、pass creation CPU 时间/失败计数，Vulkan SPIR-V cache hit/miss/disabled、编译时间、pipeline cache hit/miss/disabled 与实际 Create{Graphics,Compute}Pipelines CPU 时间。缓存 miss 不等于一定执行 SPIR-V 编译，后两者可嵌套 pass create。
* `lp-gpu-samples`：每次实际 `pl_timer_query` 新返回的样本（不重复读 last），按整个 pass 与 reshape/FEL/peak marker 分类；融合 pass 可能同时属于多类，样本属于之前提交，不能简单相加或归给当前帧，更不是物理显示量。实际 peak buffer copy/readback CPU 调用区间、forced read、成功读与 delayed skip；嵌套 renderer/metadata 等。

每个阶段输出 calls/total_ns/max_ns；同 epoch 取相邻 checkpoint 差值，获取 steady avg 和次数，不混加 reset。用相同已验证 HDR10/P8.1 BL 配对控制，再 P5-60 用户授权样本。优先判断 HDR10 非 render 剩余是否实为 acquire/fence/队列/flush，以及 DV 额外 render 是 GPU 样本、同步 peak readback 或缓存 miss。重复关闭/开启估计诊断扰动，验收仍要求 >=57/s 及无故障，不能通过关丢帧、改同步、降质、跳过峰值/RPU/FEL 或调整资源/缓冲凑数。

实际源码栈能力与 CPU/GPU 计时可指导后续根因优化；宿主 TLS/格式/语义测试不等于实际 Vulkan 设备计时。候选不正式发布，须同一 SDK/HAR/HAP 绑定及新设备授权。

## 私有 ABI 防护

首轮 ARM64 V2 已实际编译/链接，但独立 producer ELF 门禁拦截了 `pl_vidall_perf_*` 私有 helper 的动态符号泄露（未产出任何可消费候选）。修复仅对两个 helper 声明及定义显式 hidden visibility，仍由静态链接供内部 mpv/LP 调用；不禁用 ELF 门禁、不修改其它 ABI。宿主验证真实两个翻译单元 shared link：去除 hidden 的负例必须出现两个 dynsym，修复版二者不得出现并且公开的测试 probe 仍可链接/执行。目标 ELF 仍需独立重建和验证。
