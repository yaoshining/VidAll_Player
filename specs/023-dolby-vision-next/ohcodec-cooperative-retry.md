# OHCodec cooperative retry 候选（不改变配对/渲染策略）

第二轮真实 TV 合成 10.01s P7 MEL/FEL 都仅219/240 BL Surface PTS，末端约9.09242s，median约202ms。MEL/FEL实际配对/reshape与FEL NLQ dispatch已正证；瓶颈并非仅FEL shader。P27 release-end到下一事件 median 201.236ms，native acquire/release自身约0.1–0.3ms。EOS timeout时平台报告8 user-owned输出、2 server输出，随后flush及旧token render失败。单凭日志不能断言GPU总耗时或所有平台缓冲分布。

锁定 mpv0.42: vd-queue默认关闭，`lavc_process` 与 EL pairing 同一图。普通 receive EAGAIN 请求输入；接受NULL后无新packet，且 native阻塞等待会阻止同图pair/VO继续消耗。在同步图中固定输入/输出等待会让已持有的BL迟迟无法送往下游。已有8帧额外hint仅调整AVHWFrames固定池，OHCodec device-only不能据此宣称平台容量；不改变8队列、硬解/软件EL或渲染质量。

与 A 协作协议：
- A新 FFmpeg private AVOption `ohcodec_async_receive` 默认0，`ohcodec_retry_pending` READONLY 0/1。B必须实际识别OHCodec hwdevice、两个option、启动单次唤醒worker及成功set后才开启。旧/其他decoder完全沿用 legacy。异步等待每次最多2ms由A负责，真正EOF/错误及累积等待上限由A负责。
- B收到 EAGAIN+pending1或已接受NULL，停止读输入并按monotonic 5ms延后唤醒。NULL只成功送一次，真实EOF清除；send EAGAIN按原pin unread同一packet，但避免立即自唤醒循环；普通 EAGAIN+pending0仍由正常demux pin唤醒。连续1000次send-EAGAIN（中间无成功frame/send）保留原packet且报错退出；不消耗暂停或网络等待。图无输出需求时不能继续读/送。
- Worker只调用线程安全 `mp_filter_wakeup`，不碰codec、Surface、AVFrame、pin。单次deadline可合并；其他pin活动不能缩短等待；reset/reinit同步cancel，destructor先join再释放filter。现有EOF defer/seek/close、owner terminal、host recovery处理不变。已入图旧wake不持有任何旧frame/packet。
- Host测试编译真实patched `lavc_process_retry`（独立pin/codec doubles）及实际pthread monotonic worker：hardware wait/packet feed区分、send EAGAIN精确unread、接受NULL仅一次、下游背压无receive、真实EOF、legacy/错误、取消/重挂/销毁。不是TV验收。

验收：同一10秒MEL/FEL实际正常速度、完整240帧/EOF，恢复链不出现旧token、无超时或unsafe释放。检查A等待统计和B协作opt-in实际日志，P5/8.1/SDR、seek、切源、stop/close、音频、host survival保持原门禁。若仍尾端异常再用真实观测定位，不直接缩/增池或隐去错误。
