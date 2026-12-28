# 4K60 性能诊断与普通 OHCodec EOF 候选

## 证据与边界

已在上一候选真机观察 P7 MEL/FEL 240/240、约 23.5fps、正常 EOF、FEL 的实际增强层 dispatch；P5 60fps 两次约 43fps 的原生 acquire/reshape submit，异步关闭后仍相同。因此不把屏幕 refresh/display-fps 约 60 当成唯一画面 60fps，也不声称缩小异步范围改善了性能。P8.1 普通同步 EOF 实测 239/240 后等待超时并在故障后才出现最后一帧，这是独立正确性缺陷。

新候选仅对实际 OHCodec 协商 `ohcodec_async_eof=1`（普通 feed 同步；接受 EOF 后异步 drain + 现有 generation timer）。仅已确认 P7 BL/EL pair 保持全程异步。拒绝未接受的 NULL 时保留精确包；接受后不重复提交 NULL。旧 SDK 不声称新能力。保留 5s 有限主动等待、现有终局/故障/恢复语义及 64/6 ABI 门禁。不能绕过 native 错误或声称真实 EOF 通过，须新实机验收。

## 显式性能观测（默认关闭）

测试创建播放器时传 `PlayerOptions.perfObservation: true`，仅在 mpv initialize 前设置候选专属 `vidall-perf-observation=yes`。生产默认 false；无新增逐帧日志、无画质/同步/帧率/解码/缓冲策略变更。实际 OHCodec 仅在显式标志下开启 `ohcodec_perf_observation`。日志按固定 128 次 checkpoint、reset/destroy 汇总；同 epoch 的累计值求差，不能把多个 reset 相加作 FPS。无媒体 URI、帧内容及文件路径。现有 P27 生命周期日志不在此改动中。

* A：`OHCodec perf v1` 平台 input/output 与 enqueue/return、等待等计数；按实测字段解释。
* B：`VIDALL_PERF_V1 stage=decoder-avframe` 是成功 `avcodec_receive_frame` 返回、尚未进行 mp_image 转换；`VIDALL_PERF_V1 stage=decoder-delivery` 真实 MP_FRAME_VIDEO 交付（hardware 区分 BL 硬解及软件 EL）；`vo-attempt` 实际 VO 调度（可能重复显示）；`vo-drop-before-draw` 是在 draw 前实际跳过；`vo-draw-call` 是 driver draw 调用，不代表有效渲染；`gpu-valid-submit` 是成功 render 且 swapchain submit 成功，PTS 是该 draw 当前帧，不能推断显示面板计数。
* count、valid_pts、adjacent_distinct、nonmonotonic 是累计观察；adjacent_distinct 只是相邻已知 PTS 的变化次数，不是全局去重；first/last_ns 为同进程 mp_time_ns 的相对时钟，不能与其他时钟域直接比较。pts_span_s 为最后与首个有效 PTS 差。有效 PTS 不单调或重排须单独解释。
* map/render/submit/draw/flip 的 count/total/max_ns 为 CPU 墙钟调用区间，彼此可能重叠，不可简单相加；flip 包括 swap 等待，不是物理呈现。reshape GPU samples 为 libplacebo 回调实际计时样本，可能延迟/缓存复用，不是当前帧 GPU 延迟或每帧独立 GPU 计时。
* 测试输入、同一候选和设备、会话及 reset epoch 必须对齐；不得公开用户文件名、路径、原始日志。默认关闭和开启分别跑三次，比较新增汇总观测开销；若结果改变，报告观测扰动而非性能改进。

## 术语速查

`decoder-avframe` 指底层解码返回帧；`decoder-delivery` 指播放器解码包装层真正交付的视频帧。`vo-attempt`/`vo-drop-before-draw`/`vo-draw-call` 分别是输出调度尝试、绘制前丢帧、驱动绘制调用；`gpu-valid-submit` 是渲染及交换链提交均成功的观察，不能等同实际面板呈现。`checkpoint` 是同一次会话的累计检查点，`reset`/`destroy` 是重置/销毁边界；采样时只对同一 epoch 的累计值求差。

## 后续受控素材和通过判据

在离线工具链生成 15–30 s、3840×1920、60 fps HEVC Main10、固定 x265 参数/GOP/码率、确定性运动图案。先同一 local 文件三次，后同 NAS 传输对照；固定播放器参数、音频/silent 对照、热机/播放区间（至少 10s）、记录重启/seek/暂停排除段。SDR 与 PQ/HDR10；P8.1 采用同一合法 HDR10 BL（无 RPU vs 合法 RPU，逐包/解码验证）。P5 的 BL 为 IPTPQc2，不得把去掉 RPU 的 P5 误称 SDR。P5 取已获用户授权的实际样本，仅匿名编号。P7 用已验证的 240-frame MEL/FEL 合成样本，P8.1 另含静音真实 EOF。

仅在用户另授权设备安装回退与候选后，旧稳定版/新候选做同素材、同参数、同测量方法的受控 A/B；历史 display-fps 不能代替旧版同窗口实际画面计数。60fps 目标稳态 >=57/s 独立源 PTS acquire 与 submit、媒体时间推进正确、无 native 错误；记录原始 PTS 跳跃与 VO drop；禁止以强关 framedrop 或放松 AV sync 伪造通过。普通实际 EOF 无 timeout/故障且所有预期帧；P7 240/240 正常 EOF、MEL 不申请 NLQ、FEL 实际 NLQ dispatch+submit 保持。GPU submit 和显示时钟仍不能证明面板物理输出。宿主测试仅验证聚合/策略和源码绑定，不能替代设备执行。
