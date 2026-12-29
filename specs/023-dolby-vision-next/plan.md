# Plan 023 · Dolby Vision 升级和候选交付

## 上游锁与分工

- mpv `v0.42.0` commit `b0841e8c4d156b8403dc1876c4cbd9011eb583f3`，FEL PR [mpv #17932](https://github.com/mpv-player/mpv/pull/17932) merge commit `99b4c12cccb4d8d3f72b41944cb6c640e2156650`。读取 `demux/dovi_split.c`、`filters/f_enhancement_pair.c` 和 `video/out/vo_gpu_next.c`，缺少 `dovi_split` BSF 时会退化。
- FFmpeg 9.1 `74e4393595cf2b5857f0da925c4e0dd74ea306e5`，动态版本 avcodec63、avformat63、avutil61、avfilter12、swscale10、swresample7。A producer 分支独立构建；B 不重建 FFmpeg。
- libplacebo `v7.387.0` commit `275f7dea27924cdd34ab2e6c20e448b6bc4fab65`；固定 `-Ddovi=enabled -Dlibdovi=enabled`（`src/meson.build` 要求 libdovi >=1.6.7）。当前 libdovi-3.3.0 commit `108f7892fa9c5c5b24caec29f2289cf805e52119` 已满足声明最低版本，但必须新构建验证。
- 本仓当前 `native/config/sources.lock.json`、`release/inputs/004-normal-core` 和 `scripts/test/cloud-build/producer-input-lock.json` 仅认旧精确输入。新候选锁不是构建许可，不篡改旧锁或历史测试。
- 独立 A：升级 FFmpeg + producer 运行时交付。B：mpv/libplacebo 平台移植规划、源锁、消费门禁、诊断/兼容测试。C：VidAll 路由、降级提示、实际 HAP。最终串行 FFmpeg SDK → 同 ABI 新 mpv → 完整八库 → HAR → HAP → 真机。设备不可用时保持待验证。

## 平台补丁移植顺序（必须先锁定真实源码，再应用）

1. 从 upstream v0.42.0 原始提交分支出发，记录 ErBWs 0.41 OHOS patch delta（`6edeee00a07b9b76f197aa71eee3d029fb090de4`）及 A 侧真实 producer 的 phase28/29/30/31 恢复源。不要把旧整文件拖进新树；审计完整 patch inventory/hash/冲突。
2. 重放原生 OHOS 窗口、vulkan `ohosvk`、EGL、OHCodec mapper、`ohaudio` 与私有 libmpv ABI；先做 idempotent standalone patch check，再构建 host 项目。上游新 `vo_gpu_next.c` 的 `hwdec_slot`/EL slot/ownership 与 producer 既有 `hwdec_ohcodec_pl.c`、`misc/dispatch.c`、`video/decode/vd_lavc.c`、`video/out/vo.c` fence 直接重叠。重点保留 BL/EL 分别取得、释放、seek/reset/EOF/terminate quarantine 及关联 API，而不是简单双 copy lock。
3. 必须保持既有共享/私有符号和兼容：`mpv_ohcodec_terminal_api_version/register/enable/snapshot`、`mpv_host_recovery_api_version/generation/audio_pending/stop_audio`、`mpv_host_loadfile_async`、`mpv_host_fault_snapshot`（以新 manifest 对照实际旧全部必需导出），正常音频错位/永久挂起策略不变；A 必须检查上游新 ffmpeg API/头和 OHCodec ABI。
4. OHOS 原生 interop 私有扩展不属于上游 vanilla libplacebo。现有 fork 使用 `PL_SAMPLER_EXTERNAL_YUV`、`pl_opengl_wrap_params.sampler_type` 与 `pl_vulkan_wrap_params.{pl_format,image_view,sampler}`，新版仍需迁移 [ErBWs external YUV 补丁](https://github.com/ErBWs/libmpv-ohos-build/blob/375719bfed00648800fefe1f7cf94284b8650b8e/patches/libplacebo/support-external-yuv-zero-copy.patch)。候选补丁已固定 commit/blob 且对 v7.387.0 的 9 文件共 20 个 hunk 唯一上下文匹配，真实 git apply/构建结果由独立 GitHub 宿主预检采集。不得据此认定 GPU descriptor/immutable sampler 及双 BL/EL 导入生命周期已验证。
5. libplacebo 新 shader `sh_dovi_compose_nlq` 只有存在 enhancement shader、Dolby Vision repr 且 `nlq_active` 时执行；`frame->enhancement_layer` 只代表已进入候选渲染路径。renderer 必须有实际合成执行、成功输出的可观测确认；如上游无已执行属性，新增仅改变诊断的最小 instrumentation、通过同代 frame 唯一归属做追踪。不得根据 vo/metadata 假造 rpuApplied/FEL。
6. 依据实际设备 decode slot 可用性与媒体帧能力选择。不能为追求完整 FEL 强制开启两路硬解；若不足应证明资源释放、合理 fallback，P5 无兼容基层时 fail-safe，不错误输出色彩。现有 `--hwdec=no` 软解样本继续作为基准，4K 双层负载单独量化。

## 初始 source patch 预检

`native/patches/dolby-vision-next/mpv-v0.42.0-ohos-initial.patch` 是从原 OHOS fork commit 6edeee00… 的 30 文件单提交 delta 重放到 v0.42.0 的初始适配：28 文件修改/新增，其中 vd_lavc autoprobe 与 Vulkan 扩展列表两处上下文映射；旧 9 个 set_color/GL/Vulkan/VO 通用 hunk 已被 v0.42 上游 bool 色彩回调及 external_params 流程取代，避免重复覆盖；两个新增 OHOS context wrapper 改为 bool 并返回既有 `vo_ohos_set_color`。上游双 mapper / EL pairing 代码不被覆盖。旧 OHOS vo_ohos_set_color 即便 Window setter 失败也可能返回真，不能当实际输出证明；该缺口应独立测试/修正，不作为 FEL 通过依据。

独立 GitHub-hosted `Dolby Vision 源码补丁候选预检` 仅下载锁定的公开 mpv、libplacebo 和 builder commit 并执行 `git apply --check`。不触发 iMac 真机、不编译目标、不夸大源上下文匹配为 OHOS port 完成。A producer 需要继续移植 phase28–31 真实恢复/终局、音频 guard、SMB patch、Vulkan SDK headers（mpv 0.42 上游要求 Vulkan 1.4.309 headers，必须证实 OHOS SDK/扩展匹配，禁止定义虚假 feature），锁定最终补丁与完整 build evidence。libplacebo `remove-unnecessary-atomic-test.patch` 按真实目标工具链错误及已有 producer 使用情况重新审查，不提前绕过检测。

## SDK 预检与真实候选

新 `native/scripts/verify-ffmpeg9-sdk.py` 为独立消费预检：
```bash
python3 native/scripts/verify-ffmpeg9-sdk.py \
 --sdk /isolated/candidate/sdk \
 --manifest /isolated/candidate/sdk-manifest.json \
 --expected-producer-commit <已审查的完整producer提交>
```
预检不安装、不重建、不修改 004 历史输入、不允许正式发布；manifest schemaVersion=1/id=ffmpeg9.1-ohcodec-no-smb/source.ffmpegCommit/version/producerCommit/targetAbi/formalArtifactAllowed=false/diagnosticInjection=false/libraries/files；以 A 最终实际交接进行联合一致性审查。测试只用临时 metadata 夹具，真实 ELF 和运行时检查后才能切换。完整八库候选单独标识 `004-normal-core-ffmpeg9-dovi`；不得沿用旧版本与旧目标证据较验脚本中的等 SONAME 限制或伪造通过。

## 公共观察协议（增量兼容）

原 VideoParams 的 0–14 pipe 字段保持不变。在 native 能够证明当前 media generation 与 Surface generation 同源时，尾部可选增加 8 个字段：
```
|dv1|profile|compatibilityId|rpuApplied|elPresent|elType|elApplied|outputRange
```
profile 1–127，compatibility 0–15，布尔 0/1，空值表示未知；elType MEL/FEL；outputRange SDR/HDR10/HLG/unknown；现阶段拒绝 DOLBY_VISION 原生输出字符串。严格 native 同代投递（现有 callback/epoch fence）且由 ArkTS 再检查，不缓存跨代状态。非 Vulkan 不接受 RPU/FEL 已应用，EL 已应用需同快照 FEL/存在/RPU 成立。无后缀时 SDK 正常发送普通 VideoParams，字段缺失。当前 draft 只接通经过校验的消费接口；A 未交付带观测的 producer，**不会主动填充任何已应用 true**。后续 producer 属性/事件需实际携带媒体代和窗口/Surface 代，使用真实 renderer 信息而非日志字符串猜测。runtime capability 另须真机 capability 探测及 schema，构建 flag 不是设备能力，缺失不得视为支持。

## 回归及交付

- 先 Host parser/旧协议/非法字段/旧代/新代测试，再 ArkTS/Hypium 编译；当前 cloud executor attach 失败，使用 GitHub connector 建立 draft 待 CI 验证，旧内核即使 CI 通过也不算新 FFmpeg/FEL。
- 使用原有 iMac 自托管非交互分支 CI，不在 MacBook 开发或安装；最终 HAR 主线的既有云端 macos-26 规则不改变。
- 取得真实 A SDK、mpv build、动态 symbol、source SHA、完整 SBOM 后才更换候选输入，按 Spec023 SC-01–04 联调设备。P7 A/B 禁止使用受保护的影视素材作为提交证据；设备样本仅匿名合法、自有夹具及采集结论。

## 宪章一致性

本阶段只新增 ArkTS 明确类型与内部解析、候选锁与隔离预检，不新增 HarmonyOS 敏感 API，不变更公开生命周期或焦点。保持 API 15/19/22 既有兼容门禁，媒体、资源、路径权限及日志脱敏约束不放宽。后续任何 native renderer、双 decoder/mapper 变更须按现有资源、线程、终局保护、API19/24 真实设备与现有测试验证。新增第三方依赖版本和许可证需重新审查，未完成状态不宣称正式支持。

### OHCodec 生命周期候选移植（第二层补丁）

- 在已应用 v0.42.0 OHOS 初始补丁后，再应用 `mpv-v0.42.0-ohcodec-lifecycle.patch`。基线为 ErBWs 6edeee00 与 ohos_ijkplayer Phase29 normal / Phase30 consumer handoff 的源快照，未引入 concurrency TEST/DIAGNOSTIC 宏。逐文件 47 组历史差分中 38 组唯一上下文匹配，9 组按新 upstream API 手工迁移。
- 保留 v0.42 keyframe gate、EL pairing 和独立两个 renderer slot；OHOS 初版仅 BL 硬解、EL 软件解码，防止两个硬件 producer 争同一 NativeImage。即使上游错误选择相同 OHCodec owner，也拒绝将该 EL 当作另一有效硬件层；未知/降级不能报告 FEL 成功。待独立 NativeImage/多解码器真机证明后再开放 EL 硬解。
- 双 slot 同一 VO thread 的 drain 顺序：先检查已锁存 UNSAFE owner，GPU 完成后 reset queue，再执行 BL/EL drain，任一 UNSAFE 停后续清理并转 terminal，安全释放错误保留最高严重度。normal terminal 四个公共符号和首次锁存接管保留。EOF 只在真正新 packet/seek/close 消耗 reset，并保持 v0.42 keyframe gating。
- 临时 detached worktree CI 验证连续两层 patch apply，libplacebo private external-YUV fields source contract，宿主编译运行真实 terminal C/公共 API 与双 slot drain-pair helper。宿主夹具不执行 OHOS NativeImage/Vulkan target 组件，不能代替完整交叉编译、GPU/设备或源闭包验收。
- P5 受控样本 ID P5-L6-25、P5-L9-60、P5-L9-60-highrate，P8.1-L6-24 来自用户授权的匿名核验；不上传媒体。P7 MEL/FEL 使用自行生成、许可明确的独立 HEVC BL/EL+RPU 测试素材；公开 FATE 容器样品仅配置解析证据，不宣称 FEL 已应用。

### P7 合成输入可重复生成门禁

独立生成器锁定 GPL-3.0 upstream 文件 Git blob，不复制其源码到本项目。运行临时独立 Python 模块生成原创 24 帧 4K BL/1080p EL，RPU 为固定 MIT 384 bytes 测试矢量，工具 dovi_tool CLI 2.3.5 单独锁 SHA（不等于运行时 libdovi 3.3.2）。工作流仅上传两份短 raw HEVC 和证据清单，独立核验 BL marker 每帧顺序，FEL EL marker 与残差，MEL EL 中性，RPU access unit 数、实际 profile7/MEL/FEL。宿主 FFmpeg/x265 版本写报告；MP4Box 与新版 FFprobe container check 仍独立门禁，raw HEVC 不被误报为 MP4/可真实播放的 P7。待合法生成 MP4 使用同样锁定工具链运行原生成器完整路径，目标验收必须记录同一素材启用和禁用 EL 的像素/渲染差异。

已通过 CI 52074741055 的独立 raw + MP4 封装验证，artifact 17961992897 包含两个原创样本、报告和源锁；两者 P7 L6 compatibilityId=0，实际 BL/EL/RPU 标志及 hvcE 存在，24 帧每包一 RPU、时间戳有效。FEL 中心残差代码 512→640、MEL 保持 512，独立解码 marker 顺序 0..23。Mac 后验已复核并保存测试素材。本证据只覆盖输入，不是设备实际显示。新增 host C fixture 测试 FFmpeg9.1 dovi_split 对完整容器真实包的 BL+RPU/纯 EL 选择、hvcE 交接与 PTS/DTS，严格与目标设备验证隔离。

### 八库消费门禁

`native/scripts/verify-dv-combined-sdk.py` 从独立隔离目录读取新组合（id 004-normal-core-ffmpeg9-dovi）及明确 producer/patch commit 和 manifest SHA；拒绝旧 ABI、额外文件/symlink、未锁定库和错误状态；核验真实动态 ELF、四个 OHCodec terminal 导出、FFmpeg9.1 versioned imports、六库 header/pkg-config 及 libdovi producer 来源。它不修改封存核心、不安装 HAR、不允许正式发布。独立 metadata 负例只验证门禁行为，待 A 实际组合 artifact 后再真实运行 ELF 与 SDK 消费。

### Vulkan headers 真实 ARM64 编译适配

A run 52076667078 MPV 已编到 249/258 objects；新版 Khronos 74d8a6c 不包含 OpenHarmony legacy `VK_OHOS_native_buffer` 的扩展字符串与 acquire/release PFN 声明，而两份 external_memory struct/sType 相符。第三层 mpv patch `mpv-v0.42.0-ohos-vulkan-headers.patch` 仅 guarded legacy 声明，源于 OpenHarmony 官方锁定 c412f30，保留两扩展检查和设备函数指针检查。特别保留旧 vendor NativeBuffer handle 0x2000，而新版 Khronos 的 0x8000 并非同一 ABI。此项只修复编译/保留历史 vendor 路径，不证明新 GPU driver 实际导入；必须真机验证，不以硬编码扩展或关闭 gate 回避。

### 独立交错候选当前精确交付计划（PR #104）

实际 B source d48ca163 17 补丁在正式 main 71bc980a 后应用；真实源提取宿主 52454730302 通过。A 候选 ef38e46b448314a2efefbb1f33eecc4e65e8df5c，run 52455165339/job 162270479362，artifact 18118057180，manifest 4f4d267bbeaeb2226829293d8981ba89d8abdf37f7aa240461a36948cd5b34d7，实际八库下载复核通过；只有 libmpv 改变，FFmpeg/TLS 与其余七库完全相同。重新验证 exact-helper software Vulkan 52454976009，224256 float channels/current peak/scene metadata bit-exact，仅宿主语义，非 Pad 性能证明。B 绑定实际 ARM64 产物并通过独立 17 patch/8 ELF/64+6+2 ABI/TLS/12 packed markers 门禁 52457630112。当前待隔离 HAR 与独立 fixture 消费构建、审查、另行批准设备 A/B 后量化实际增益；以上为初始独立验证边界；当前用户已批准 A→B→C 按精确审查和实际主线产物顺序合并，仍不签名、不安装、不改变画质/同帧算法。

### 当前正式来源交接（仅 packed，不含 #107/#108）

受控相同环境的实机 FEL 输出 232 对 178（约 +30.3%），完整配对/NLQ 请求 240，P8/MEL 自然结束；实际增益与完整 24fps 不是同一判据，不改变画质或声称完整输出。实验结束恢复原版本。用户明确批准按 A→B→C 顺序合并，不签名、不安装设备。A #21 已合并 master ad00eb0cf9c69d6c65b6a1ed323e655a08484890，实际 master workflow run 52464951178/job 162302581558，artifact 18122785009，manifest 4619c590824f59906e3a4191b21a8c830e1d5bdd8a99a989323008efdf9bf50d；八库实物与实测 PR 候选 18118057180 完全同 SHA，保持原 TLS/HW 和 17 源补丁 d48ca163。B 当前独立消费明确绑定 master，必须再核对实际下载/头 ABI 和当前源码、审查及 staged HAR 后由根协调者合并；之后真实合并 B main source HAR 重建和 C 正式绑定另行核验。不将候选声明改成设备已验收或原生面板 DV，不混入其他独立候选。

### 当前 DV 输出快照候选（独立 #107，保留正式 packed 基线）

以实际已合并 B main 71bc980a、A TLS master 为基础。新增第 17 源补丁和独立 56B v1 read-only ABI `mpv_host_dv_output_snapshot_v1`，固定结构尺寸、偏移/枚举、唯一 public export、完整 SHA；共享现有实际 NativeWindow+admission 锁与 epoch。VO 在成功 render/submit 后、既有 HW admission commit 之前记录 DV flags 与实际 GPU target transfer/primaries。未知选择、多源 mix、旧 frame/seek/load/Surface 不宣称已应用；无活动 residual 不能推断源 MEL；profile/compat 未保留时缺失。B 每一 videoParams 都生成完整 dv1+hw1，仅接受同代，旧 SDK 不假装有能力。A 独立构建、B 实物 ABI gate 须拒绝旧 16-source SDK 并要求 exact header/new export；之后真实 HAR/C 消费/设备验收。当前宿主 17 源链及实际 C/C++/TS 逻辑回归已通过，不代表运行设备。保持 UI 文案、RPU/FEL、峰值、滤波、质量及同步。

本次独立 #107 已取得基于正式 TLS master 的真实 A 候选 ed51fdc56c7301ddbf481a740c03b9a1f8f6da65 / run 52458839260 / artifact 18120061306（manifest 501d521275b9ebfcd8fdc231f4a242a9869ae1378b8e1059fc18d1223e5e52b5），ARM64 新 17 补丁、64+6+2 旧 ABI、新 DV 56B 头与唯一 export、TLS、重新下载均通过；其余七库与正式基线一致。B 固定实际候选并独立核验，真实 HAR/C 消费/实机与当次审查仍待，不额外改变 packed，不合并安装。

历史候选上述 17 补丁及独立产物仅作为原始验收记录；当前同步正式 B main 596afdc1 / A master ad00eb0c，保留正式 packed 17 补丁并附加 DV 输出快照为第 18 补丁，旧 SDK 不可作为新组合的交付。需重新运行宿主源链、ARM64 发布前候选构建、B 独立 ABI 和 C HAR 消费验证；未实际完成不得标记通过。

当前 18 补丁 source CI 52480532321 通过；A 实际合并基线派生候选 3968d73b / run 52480812476 / artifact 18129141519 已完成 ARM64 构建及下载后核验，libmpv a97fae4a373c03f98afc134f63a090b3b1b223ed56afb6e43f897a696f7d130b，其他七库与正式基线一致；本次绑定新 SDK 并补齐独立 DV 头/manifest 正反夹具。新 B/C 消费及目标设备验收仍待，不得宣称正式发布。

- 2026-12-29 正式 FFmpeg master `ad15662a23fd43218192e39231642d495af9e7ba` / [run 52524089510, artifact 18147606156](https://github.com/yaoshining/ohos_ijkplayer/actions/runs/52524089510/artifacts/18147606156) 已实际核对 ZIP/manifest 与先前候选的八库逐字节一致。HAR 组合快照显式校验两个实际观测代：同一次 videoParams 若两个已确认 native 快照的 VO epoch 不一致，则整体降级 unknown；未取得 HW 正值时仍可接受独立有效 DV 证据。源提取回归覆盖跨代双向错配、重新同代、HW pending 与 policy-disabled，非真实设备验收。
