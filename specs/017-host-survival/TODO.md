# VidAll_Player 故障恢复交付：四项待办

更新时间：2026-11-15。当前进度：**3 / 4 完成**。

日常查看及勾选入口：[Todoist「Player」](https://app.todoist.com/app/project/player-6j294wJX64V7p54G)。本文件是仓库内同步总览；详细实现任务保留在 [tasks.md](tasks.md)，当前包与验收边界见 [latest-delivery.md](latest-delivery.md)。

目标：播放器故障时主应用和列表保持可用，安全恢复后继续播放；未标记视频优先硬解，问题视频单独记忆兼容选择。这是 #91、#92 合并后的 Spec017 后续工作，不是重新修复已关闭的 #89。

- [x] **1．修复 API24 音频打断失败。** 2026-11-14完成：c7d56ee原始iMac CI HAR，API24 Mini 1.0.60/1.0.64实际Alarm打断后暂停，解除后保持暂停，单次手动继续恢复进度和声音；两轮实际内录已完整导出并分析，九个窗口全部通过。根因及修复为T050共用userData与T051局部音频符号查找。见[最新焦点证据](device-evidence/t054-normal64/README.md)。未取得系统服务SendInterruptEvent日志，不宣称有该日志；不替代API19TV或物理扬声器听感。
- [x] **2．完成两组故障恢复音画验收（API24独立诊断）。** 2026-11-14完成：关闭故障PID59902、全局故障PID33028前后保持不变；实际OHCodec/Vulkan、手动返回列表/新开其他视频、运动画面、实际录音新音存在旧音消失、晚关闭及隔离上限均有证据。见[关闭故障](device-evidence/t054-fence/README.md)与[全局手动恢复](device-evidence/t055-global/README.md)。生产基线c7d56ee，故障HAR为本地独立诊断，不冒充CI或API19TV正式入口。
- [x] **3．完成核心五项体验验收（API24 TV）。** 2026-11-15用户批准收缩为正常播放、暂停恢复、跳转、关闭、坏片后返回列表续播。使用原始生产CI HAR，真实设备/PID/实际声音分别核验。永久底层挂起和全部预算耗尽迁移至[Issue #93](https://github.com/yaoshining/VidAll_Player/issues/93)，非本次交付阻塞；相关实验保留但不默认切入生产。同PID30178，原CI九库不变，五项功能/10个核心音频窗口通过；系统瞬时20ms交接尾段及物理同步边界另列，不宣称全部音频窗口全绿。见[T068证据](device-evidence/t068-diagnosis.md)。
- [ ] **4．提交到 main 的 PR、完成 CI 交付及 TV 正式接入回归。** 前三项完成且达到既定真机门槛后提 PR；审查、检查通过后合并，交付原始完整 CI HAR、源提交、实际构建机器、HAR/九库哈希、架构边界及迁移步骤。由 TV 按 [#372](https://github.com/yaoshining/vidall-tv/issues/372) 接入，从 API19 TV 正式文件入口完成回归；ARM64/x86_64 差异明确处理，不混旧桥或静默删除架构。对应 T006/T007。完成日期与证据：待补。

## 更新约定

执行本任务时每完成一项，同步勾选 Todoist、本清单和详细 tasks 中的对应任务，填写完成日期、源提交、验收链接。部分完成、仅构建/CI通过或其他设备通过不提前勾选。第4项只有交付和消费端正式回归均完成才勾选；中间进度写在对应项下。本清单不设置定时轮询，不再维护 Linear。

Todoist 任务 ID（按上方四项顺序）：`6j295Q448pg9QX8p`、`6j295Q6Rx6RQgxvG`、`6j295Q6WFFfJ74fG`、`6j295Q7jffjHC3qp`。后续会话复用这些条目。

所属分区：**Spec017 · 故障恢复交付**，分区 ID：`6j296fXM7c27Vg7p`。
负责会话：[修复 issue #89](thread://01a1bccc-e2cc-7a13-8cd6-31aae7079fb0?hostId=local)，thread ID：`01a1bccc-e2cc-7a13-8cd6-31aae7079fb0`，host：`local`；归属更新：2026-11-15。会话名称沿用历史标题，当前工作为 Spec017。交接时同步更新 Todoist 分区及步骤的负责会话。

## 已完成的历史

下方逐日进度是当时快照，以页首3/4与最新证据为准。

- 北京时间2026-11-09 18:35：[PR #91](https://github.com/yaoshining/VidAll_Player/pull/91) 合入 main，[#89](https://github.com/yaoshining/VidAll_Player/issues/89) 随之关闭。
- 北京时间2026-11-11 08:39：[PR #92](https://github.com/yaoshining/VidAll_Player/pull/92) 合入 main，增加单会话故障隔离。
- 当前分支：`codex/host-survival-contract`；生产候选：`c7d56ee`；当前证据T054/T055，当前为[PR #94](https://github.com/yaoshining/VidAll_Player/pull/94)（未合并）。

API24 平板不替代 API19 TV 正式入口验收；FFmpeg 和 VidAll_TV 的代码不在本 Player 任务内修改。永久平台挂起仍是未解决限制，不能因列入待办而视为需求已满足。


2026-11-13最新进展：实际HarmonyOS7.0.0.111 Air（不是API24）在坏片返回、正常视频首帧后Cpp Crash，尚未触发Alarm。第1项先处理该新增阻塞；T049补独立诊断的崩溃收证/音轨导出，四项均未完成。详情见[本轮失败记录](device-evidence/t049-native-crash.md)。

2026-11-14进展：T050修复现代OHAudio写入/中断共用userData的AO/token冲突，真实注册语义先红后绿。干净上游派生的7组音频回归、94项完整宿主和本地完整九库HAR核验通过；准备推送iMac CI。API24焦点和API26崩溃未复验，仍为0/4。T049已在API24保存实际内录到设备个人目录，但尚未取回音轨，不能勾选声音通过。

2026-11-14设备更新：b13aa09 iMac CI通过、1.0.53已在API24 Air复验，仍SYSTEM_PAUSE_MISSING。坏片返回及新会话硬件画面有证据，实际声音/焦点未通过；见[当前复验](device-evidence/t050-device-result.md)。永久平台挂起限制见[第3项复核](device-evidence/t050-permanent-audio-limit.md)。

2026-11-14 T051：API24 Mini无录制启动日志发现OHAudio注册错误3，未完成音频初始化；已先红后绿补官方库句柄查找及失败阶段日志。c7d56ee的94项宿主、7组音频和本地完整九库HAR核验通过，iMac CI构建中。设备根因仍待验证，四项不勾选。

T051/T052实机更新：1.0.55/API24 Mini同PID61107坏片返回、OHCodec/Vulkan新视频、暂停/恢复/seek/退出重开完成，音频初始化错误3消失。1.0.57录制STARTED并到达“打断解除，等待手动继续”状态，取日志时登录失效；手动继续后进度/PID/音轨未确认，两组故障仍未完成。见device-evidence/t051-t052-device-result.md。四项继续0/4。

T052重登后复验：API24 Mini 1.0.57前后PID23494一致，手动继续后到达focus-flow-completed-audio-pending并完成暂停/恢复、seek及OHCodec/Vulkan关闭重开；早期焦点逐事件日志和实际音轨未取回。T053两组新核心诊断包已完成准备。T054有界剪贴板证据导出先红后绿、工具回归与三组ArkTS构建通过，九库与各自来源HAR一致，尚待实际传输校验。46d877c iMac CI已通过；四项仍0/4，Todoist已同步。

2026-11-14 T054/T055收尾：前两项已完成并同步Todoist，真实内录与完整事件保存在device-evidence/t054-t055-artifacts.json列出的本机持久目录；10套音频工具回归及硬件资格/页面集成回归通过，1.0.65 ArkTS构建及九库一致性通过。第3项仍阻塞，第4项待前置；API26历史崩溃独立复验尚未完成，T050保留开放。

2026-11-14第3项方案调查：优先验证应用回调/音频输出与视频会话解耦；永久平台调用另需安全断开/回收依据。实验拆解见[T056方案](audio-recovery-options.md)，仍为2/4，未修改生产实现。

2026-11-14要求更新：第3项增加音画同步和版本范围验证；若缺陷仅API19TV则只修改该路径，目前无专属证据。系统音频服务/驱动整体失效的提示退出例外见R8/S28；第3项仍未完成，状态2/4。

2026-11-14 T056实现：回调内平台查询和过期now已先红后绿，另修复缓存失效后的路由归零。未新增PCM队列或自动退出。最终94项宿主、27项时钟、31项输入审计和本地完整HAR通过，准备iMac CI；真机同步与永久未知调用仍开放。见[根因与验证](device-evidence/t056-audio-clock.md)，总进度仍2/4。

2026-11-14 T056/T057更新：cbfc586已通过iMac CI 43551454429并取回原始HAR/九库；同步工具12套回归、90次源素材同步及200ms错位负例通过。1.0.66已自动上传并在两台API24 Mini安装，但云画面冻结，未完成录制，已释放免费会话；无新设备通过结论。见[t057准备与阻塞记录](device-evidence/t057-preparation.json)。第3项不勾选。

## 非阻塞后续事项

[Issue #93](https://github.com/yaoshining/VidAll_Player/issues/93)：多次底层永久挂起耗尽资源，仍未解决。Todoist独立分区Issue93 · 永久挂起资源耗尽；分区ID `6j2R3M4j2v79HFvG`、任务ID `6j2Qrmww9VXrF39G`，迁移后保持未勾选。

2026-11-15 T069：用户授权先进入PR审查，[PR #94](https://github.com/yaoshining/VidAll_Player/pull/94)由`codex/host-survival-contract`指向`main`；API19正式入口和完整x86_64缺口在正文显著标注。bc85db8的iMac原HAR/九库已核验，102项宿主、原生来源和诊断CI通过；自动审查因额度/体积限制未完成。当前证据见[CI记录](device-evidence/t069-ci.json)与[跟进记录](device-evidence/t069-pr-followup.md)。第4项仍开放，不以PR/CI代替最终交付。

2026-11-15 T070：时钟线程关闭锁序已核对；当前join在remove取得control前，真实函数四种交错通过，持锁join负例稳定检出。仅新增回归/CI/证据，未修改生产关闭顺序，详见[复核与CI回执](device-evidence/t070-audio-close-order.md)。这条锁序疑点已处理，PR仍未合并，根清单3/4。

2026-11-15 T072：PR94已合并main，提交8a3ce572fb4b534cb4308db4c5f7c356cea5332b。主线云端门禁43724707208、固定同提交HAR构建43724960599正在跟进；完成后提供原包/九库哈希及TV迁移。API19正式入口（Todoist 6j2g2F397Qhmp3jp）及x86_64完整交付（6j2g2Cx8C3QRMQvp）独立保持开放，#93不变；主线交付子项6j2g2F2QrPfrJFPp。第4项仍包括消费端正式回归，总清单不提前勾选。

T072完成回执：主线完整CI及原HAR均通过并下载核验，[原始包、九库与TV步骤](device-evidence/t072-main-delivery.md)。交付子项已完成，API19/x86_64及根第4项消费端正式回归继续开放。
