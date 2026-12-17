# T072：PR94主线交付与TV接入

2026-11-15已按用户授权合并PR94，源提交`8a3ce572fb4b534cb4308db4c5f7c356cea5332b`。主线完整云端门禁[43724707208](https://github.com/yaoshining/VidAll_Player/actions/runs/43724707208)、诊断43724707130、原生来源43724707137均成功；同提交原始HAR构建[43724960599](https://github.com/yaoshining/VidAll_Player/actions/runs/43724960599)成功。

## 下载与身份

- [下载原始HAR附件](https://github.com/yaoshining/VidAll_Player/actions/runs/43724960599/artifacts/14165139657)，ZIP内含`vidall_player.har`、`SOURCE_COMMIT`、`SHA256SUMS`。GitHub需登录并有仓库权限，附件到北京时间2026-11-29 22:38过期。
- 原HAR SHA-256：`79260c2afdca171247498289c6d6ca68ae54de5e1e0c2c13f8f2ec716f0a1adf`。已实际下载，对比附件digest、SOURCE_COMMIT、SHA256SUMS，未修改或重打包。
- 实际构建机器：GitHub托管云端Mac、macos-26-arm64，runner `GitHub Actions 1000005885`；DevEco Studio 26.0.0.851固定SDK，目标`deveco26`。主线门禁runner `GitHub Actions 1000005882`同类型。
- 原生mpv/libplacebo封存输入此前由本地MacBook Pro交叉构建，FFmpeg沿用上游预编译SDK；最终HAR由本次云端Actions构建，不是iMac包。
- 完整播放支持仅ARM64九库。没有完整x86_64产物；不混入旧探针/旧桥，不静默修改消费端架构。

## 本次原HAR九库SHA-256

| 原生库 | SHA-256 |
| --- | --- |
| `libavcodec.so.62` | `692a946baf97629287c4e23461c243b2080e91a825be11efb4ac4764972bbdd3` |
| `libavfilter.so.11` | `82b431c76910f2a826c7679b3cfb9273dd131c1566d06cee1f80818f23c2622c` |
| `libavformat.so.62` | `106d9d216b11c45fc96c5b0073288ff7f247018a5d9aeced1bfdf612d6f40a37` |
| `libavutil.so.60` | `ba410532a07b16e018d6d57bc744576b3cfa2e246d4fa028c2adae95205777e2` |
| `libc++_shared.so` | `9b67147034bfc1d2b7b51b97b638713f90bd8ca9cf4acbcdac6cbc6d155f6042` |
| `libmpv.so` | `405ce871811e9956fce593a19651a8f50b826a8ff46612881646f0c7685afa21` |
| `libswresample.so.6` | `4244a9e1e2697bd8ec35436148d55d5e8b2c09080c40754cc505a05c5fc52e3b` |
| `libswscale.so.9` | `f1982cde4d2b6d899f99e38ae4cfb50dcda4859e9912a6b4f18913ebaf9836a0` |
| `libvidall_player_native.so` | `801eec0d6af59efa42bff93f6fcf264b715c1d3a5eaadb61969b2ef042de3cef` |

## 验证范围

主线门禁的同次HAR、独立消费者、缺失API负例、九套Hypium编译、短测HAP生成及清理全部通过；Hypium为编译，不冒称设备执行。门禁HAR为`37919d53e583933df20ace7498c2ada883e6441a523b8b4ca0ed5be2ededd327`，下载交付是固定同提交、同目标的另一次云端构建，不能称为同一HAR字节。

八个封存依赖相同，Player桥不同。核查主线HAP内桥与下载HAR内桥：差异来自内嵌源码路径多`source/`导致只读常量重排与寻址变化。1066条变化指令均为地址计算（1060 ADD、5 ADR、1 ADRP）；1065个目标引用路径归一后内容一致，14个动态符号和253个重定位引用亦一致，只读字符串归一后相同。未重新打包或改写库。详见[t072-main-ci.json](t072-main-ci.json)。这项比较不代替新包设备验收。

通用default目标的准备运行43724782160已取消，不是交付来源；该目标会含旧x86_64探针，本次只交付deveco26完整ARM64目标。

## TV接入步骤

1. 下载ZIP，取原始`vidall_player.har`核对上述哈希；一次性替换`@vidall/player`依赖、更新依赖锁并去掉重复旧Player/依赖库。不要在TV改HAR或重打包。ARM64可进入接入；仍要求x86_64的发行不能宣称已覆盖。
2. 创建任何Player前调用`await initializePlayerRuntime(context, { terminalPolicy: 'preserve-host', deadlineMs: 3000 })`。终局回调显示失败并允许返回列表，不调用退出应用。
3. 未标记视频默认`createPlayer()`，保持OHCodec/Vulkan优先。用`load`身份回执绑定稳定视频ID，仅对`onPlayerFault`的known归属写该视频兼容记忆；unknown不猜当前视频。TV持久化/重启策略归#372，手动选集暂停#371单独处理。
4. 全局终局后停用旧实例，保留旧Surface及未知资源；等待`getPlayerRuntimeStatus().recovery?.state === 'ready'`后，以`createPlayer({ playbackMode: 'compatible' })`和新Surface恢复。须实际首帧、音频成功才提示“已切换兼容模式”。本次进程全局硬解锁仍保持；重启后未标记视频再优先硬解。普通坏片/可隔离单会话按原恢复路径处理。
5. pending/timeout不能假报ready，容量不足不能无限重试或强制释放。取消旧故障订阅、过滤迟到回调；`PLAYER_EVENT_QUEUE_FULL`需重建桥会话，不记视频硬解黑名单。自动连播不能解除用户暂停或尚未结束的音频打断。
6. 从API19 TV正式文件入口回归正常播放、音频打断/手动恢复、切集、退出重开、故障返回及再播另一视频，记录原包哈希、PID、OHCodec/Vulkan与音画。API24旧证据、主机或云端编译不替代此验收。

完整合同：[normal-core-integration.md](../../../docs/normal-core-integration.md)。

## 独立缺口与清单

API19 Todoist `6j2g2F397Qhmp3jp`、x86_64 `6j2g2Cx8C3QRMQvp`独立开放；#93多次底层永久挂起仍未解决且非本次交付前置。没有修改FFmpeg或TV。T072交付子项`6j2g2F2QrPfrJFPp`已完成；根第4项含TV正式接入，总清单仍3/4，不提前勾选。

负责会话：修复 issue #89 / thread 01a1bccc-e2cc-7a13-8cd6-31aae7079fb0 / host local / 2026-11-15。
