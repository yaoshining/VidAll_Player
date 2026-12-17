# Spec017 当前候选与未完成交付

2026-11-15：四项待办 **3/4完成**。[PR #94](https://github.com/yaoshining/VidAll_Player/pull/94)已合并main；主线云端完整门禁与同提交原始HAR构建均已通过。API19 TV正式入口、完整x86_64和[#93](https://github.com/yaoshining/VidAll_Player/issues/93)独立保持开放。

## 最新主线交付：8a3ce57

- 源提交：`8a3ce572fb4b534cb4308db4c5f7c356cea5332b`；[主线完整门禁](https://github.com/yaoshining/VidAll_Player/actions/runs/43724707208)全部通过；诊断与原生来源检查亦通过。
- [下载原始HAR附件](https://github.com/yaoshining/VidAll_Player/actions/runs/43724960599/artifacts/14165139657)：ZIP内为`vidall_player.har`、`SOURCE_COMMIT`、`SHA256SUMS`；附件有效至北京时间2026-11-29 22:38。需要GitHub仓库访问权限。
- 原始HAR SHA-256：`79260c2afdca171247498289c6d6ca68ae54de5e1e0c2c13f8f2ec716f0a1adf`。
- 实际构建：GitHub托管云端Mac、`macos-26-arm64`，runner `GitHub Actions 1000005885`，工作流43724960599，模块目标`deveco26`。最终HAR不是iMac或本地产物；mpv/libplacebo封存输入此前在本地MacBook Pro交叉构建，FFmpeg沿用上游预编译SDK。
- 完整播放仅`arm64-v8a`九库；[每库哈希与CI身份](device-evidence/t072-main-ci.json)。没有混入x86_64旧探针；当前未提供x86_64完整播放支持。
- 主线门禁和下载包是同提交、同目标的两次独立构建，整体HAR/Player桥哈希不同，不能称为同一字节产物；八个封存依赖逐字节一致。差异核查结果与交付回执见[T072](device-evidence/t072-main-delivery.md)。当前原包尚未完成API19 TV设备验收。
- TV按本文末尾迁移步骤及[宿主接入合同](../../docs/normal-core-integration.md)接入，不修改/重打包Player产物。API19待办`6j2g2F397Qhmp3jp`、x86_64待办`6j2g2Cx8C3QRMQvp`仍未完成。

## 历史PR审查候选：bc85db8（不能替代新主线产物）

- [iMac原始HAR构建43703061372](https://github.com/yaoshining/VidAll_Player/actions/runs/43703061372)，源提交`bc85db8f06037a3449c23911cdbecd07de348ffb`；原始HAR SHA-256：`ada5d4c78bede7191dd55530b793efaea30e5eafedc27c9636cf7935c03f2f0b`。
- 实际runner为`yaoshiningdeiMac` / self-hosted macOS X64；[原HAR及九库记录](device-evidence/t069-ci.json)。仅ARM64九库，每库与下面T066/T068候选完全一致；总体HAR字节不同，不冒称已用新HAR完成设备重验。
- 相比56ebd3f，生产Player/runtime/mpv源码未变；本轮修复测试可移植性、回调竞争测试时序、精确检查清单及既有输入锁。102项宿主检查、原生来源及诊断CI通过，详见[T069跟进](device-evidence/t069-pr-followup.md)。
- 自动审查被额度/体积限制阻塞，未完成有效代码审查；API19正式入口、x86_64完整播放产物等缺口不变，不据CI成功自动合并。

## 设备验收依据：56ebd3f

- 源提交：`56ebd3f7cb918f2c6be2a3eb9e0683f0b8734cb0`；[Actions43624519417](https://github.com/yaoshining/VidAll_Player/actions/runs/43624519417)。
- 真实运行器：`yaoshiningdeiMac` / self-hosted macOS X64，不是云端Mac。
- 原HAR SHA256：`7d3993338a2aeb3a8b8f960b15f4fa3bd88b8f773366747c041f40bcad0d7d74`；[ARM64九库清单](device-evidence/t066-ci.json)。当前没有完整x86_64播放产物，不能混旧桥或静默删除消费端架构。
- T068本地验收壳1.0.101使用该原HAR，九库字节一致。API24 MateTV Pro同PID30178完成坏片返回、正常OHCodec/Vulkan、暂停恢复、seek及关闭重开，10个核心音频区间通过。[完整结果与边界](device-evidence/t068-diagnosis.md)。
- 系统打断后保持暂停、手动恢复通过；原200ms瞬时交接频谱失败保留，独立10ms测得20ms短尾。不是全部11窗口全绿，也不是物理面板/扬声器同步通过。
- T067独立输出适配仍是实验，不进入该生产HAR；未知停止及资源耗尽没有假报解决。

## 历史候选与证据（不能替代当前产物）

### T056历史候选

2026-11-14新增最小音频时钟修复：移除写回调内的平台时间戳查询，修正查询延迟及路由归零后的时钟计算，不增加PCM队列，不增加自动退出。最终本地94项宿主门禁、27项时钟场景与31项输入审计回归通过，完整ARM64九库HAR构建通过。具体哈希见[本地验证记录](device-evidence/t056-local-validation.json)，根因及未解决范围见[T056](device-evidence/t056-audio-clock.md)。候选源`cbfc5863832e6becd0f5aa4f099f234ef23f940d`已通过[iMac CI](https://github.com/yaoshining/VidAll_Player/actions/runs/43551454429)，原始HAR SHA256 `85f3eddab398c8312ad9fb6e49f5f96bfa6a1bc941077e920a3ec16f67407ccb`，九库见[CI记录](device-evidence/t056-ci-preparation.json)。本地包不是最终交付；下列c7d56ee设备结论不能转移给新候选。

### c7d56ee历史候选

- 生产候选：`c7d56ee765f3ffde6059979e80c8f0162089ce01`。
- [GitHub Actions构建及原始HAR附件](https://github.com/yaoshining/VidAll_Player/actions/runs/43464070369)：iMac自托管macOS/X64，不是云端Mac。
- 原始HAR SHA256：`6fda6fb1ffa0cb6d78865399e811af1a9d74ae129b518280628afa59e90f9edf`。未由消费端重打包。
- [九库哈希与CI身份](device-evidence/t051-ci-preparation.json)。`libmpv.so` SHA256：`23fd405c02f8c959bf7811c0cd1f2e40b6fd6f96384fbe8cfda6357dd5b1fb6a`。mpv受控核心由本地MacBook Pro交叉构建，最终正常HAR由iMac CI构建；FFmpeg沿用上游预编译SDK，本轮未修改或构建。
- 仅支持完整 `arm64-v8a` 九库播放。x86_64旧探针不是播放支持；TV不能静默删架构或混旧桥，需另行补齐匹配SDK/核心或显式确认产品支持边界。当前未提供完整x86_64 HAR。
- 设备独立HAP由本地MacBook Pro构建。普通/焦点HAP消费以上原始CI HAR；两组故障HAP消费T053独立完整诊断HAR，不能作为正式产物。T054/T055只修改验收程序，九库分别与来源逐个一致。

### 历史分层结果

| 层次 | 结果 | 边界 |
| --- | --- | --- |
| c7d56ee宿主与CI | 94项宿主、7组音频生产函数及iMac CI通过 | 不能代替设备输出 |
| T054/T055工具 | 10套工具回归、硬件资格/页面集成回归、ArkTS构建与九库核验通过 | 测试用本地HAP，未重建生产核心 |
| API24 Mini普通/焦点 | 1.0.60 PID45494、1.0.64 PID25123前后不变；实际Alarm导致暂停，解除后保持暂停，人工一次恢复；坏片返回、普通暂停/恢复、seek、OHCodec/Vulkan、释放重开通过 | 实际内录已完整导出，9个窗口全部通过；系统服务SendInterruptEvent日志未取回；不宣称人工听感/扬声器音质 |
| API24 Mini关闭故障 | 1.0.61 PID59902前后不变；真实OHCodec/Vulkan mapper关闭接缝注入、手动返回新片、晚关闭完成日志、隔离上限后软件解码通过；8个音轨窗口通过 | 注入返回错误，不声称复现自然驱动故障；不是永久Stop/Release挂起 |
| API24 Mini全局故障 | 1.0.65 PID33028前后不变；初始OHCodec/Vulkan，计时终局后手动返回/新片及第三次兼容重开，5个音轨窗口通过 | 全局锁保持terminal；是计时探针，不是GPU破坏；仅本次运行兼容 |
| API19 TV模拟器历史 | 62e4e3f CI原包坏片/播放/暂停/重开通过 | 旧核心、software/no，不能作当前硬解或真实声音证据 |
| API26历史崩溃 | c7d56ee尚未在该故障设备独立复验 | 不以API24通过关闭T049/T050 |
| API19 TV正式入口 | 未完成 | 后续由TV接入正式CI HAR执行 |

证据：[焦点](device-evidence/t054-normal64/README.md)、[关闭故障](device-evidence/t054-fence/README.md)、[全局手动恢复](device-evidence/t055-global/README.md)、[实际录音持久文件清单](device-evidence/t054-t055-artifacts.json)。信号分析器的deviceAccepted保持false；设备结论依据包身份、PID、实际路径、事件及音画综合判断，不能用单个分析器结果替代。

## 非阻塞极端故障与不变的安全要求

按2026-11-15用户授权，下列极端情形由#93跟进，不作为本次交付前置，安全规则不变。平台renderer Stop/Release永久不返回时，无法证明其已提交音频缓冲已停止；撤销回调、填零、固定等待或并发静音都不是停止确认。保留未知资源会占用16槽和有界执行器，重复永久故障不能无限恢复。见[第3项具体限制](device-evidence/t050-permanent-audio-limit.md)。需要平台有界断开协议，或经API19TV证实支持的独立可重建播放进程；现有公开子进程接口有设备类型限制。未获得依据前，不强行释放、不清零预算。用户2026-11-14仅允许确认系统音频服务/驱动整体不可恢复失效时提示退出（R8）；单流超时或预算耗尽不能据此自动退出，当前尚未加入退出实现。

Renderer已成功Release后Builder清理挂起属于已有T035可恢复边界；Stop返回错误但实际状态明确STOPPED属于已有T041边界。两者都不能推广到平台调用永不返回。

## TV 迁移步骤

1. 核对原始 HAR 与九库哈希，整体替换旧 Player 产物及重复依赖；不在 TV 中修改或重打包 HAR。先解决 x86_64 支持边界。
2. 创建任何 Player 前调用 `initializePlayerRuntime(context, { terminalPolicy: 'preserve-host', deadlineMs: 3000 })`；不要在终局通知中结束应用。
3. 新视频默认 standard；每次 `load` 的身份回执绑定稳定媒体 ID，只有 `onPlayerFault` 的 known 归属才能标记该视频。TV 持久化和重启策略由 [#372](https://github.com/yaoshining/vidall-tv/issues/372) 跟进，#371 手动选集暂停单独处理。
4. 全局终局后停止使用旧实例，保留旧 Surface，等待 recovery.ready 后创建 compatible 实例并使用新 Surface。只有实际首帧与音频确认后才提示兼容切换成功。普通坏片与可隔离会话故障沿用原恢复路径。
5. 按 [接入文档](../../docs/normal-core-integration.md) 处理容量错误和迟到回调；`PLAYER_EVENT_QUEUE_FULL` 是桥会话故障，释放后新建，不作为视频硬解失败标记。自动连播不能解除用户暂停或未结束的音频打断。
6. 从 API 19 TV 正式文件入口继续验证正常播放、音频打断/手动恢复、切集、退出重开、故障后返回、再播其他视频，分别保存包哈希、PID、音画与原生日志。多次底层永久挂起耗尽资源的恢复另按#93跟进，不阻塞本次交付。

2026-11-15 T069：用户授权先进入PR审查，[PR #94](https://github.com/yaoshining/VidAll_Player/pull/94)由`codex/host-survival-contract`指向`main`；API19正式入口和完整x86_64缺口在正文显著标注。iMac CI与审查待结果，第4项仍开放，不以PR创建代替最终交付。
