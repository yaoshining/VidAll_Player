# 仅 P7 实际双层 BL 协作式重试候选

联合候选在 TV 的 P7 MEL/FEL 240/240、约23.5fps、实际完整EOS已通过，但 P5 60fps 同源两轮实际帧间隙重复：9.933s 438唯一BL PTS/13.983s 594唯一BL PTS，媒体时间继续实时推进；旧版本仅有display估计，不能宣称精确回归幅度。P5-25约25/s正常。两轮P5-60协作等待input_retry622/917，实际reshape submit500/672，native wait总1.593/2.262s，output_retry0；5ms定时器仅在实际等待时安排，但新输出提前到达不能提前唤醒。估算5ms窗口约6.22/6.82ms每observed submit，加上约3.19/3.37ms native wait，可能重叠，非GPU成本证明。足以对精确作用域做受控A/B。

- 在 decoder wrapper 建立实际BL滤镜节点、创建decoder之前，用已有`sh_stream_dependent_sibling`检查存活视频双层，BL或EL有明确DV Profile7且无冲突已知profile；EL本人、缺/已absent EL、其它群组、P5/P8/SDR/未知profile不启用。不依赖post-init `extra_hw_frames`提示，也不修改共享codec metadata。
- 仅实际OHCodec、明确P7 BL配对作用域、两private AVOption/readonly getter及可用timer才启用async。新SDK其它路径强制option0，即便generic配置要求1；旧SDK无此option保留旧行为。实际协商错误仍fail-closed。原FEL配对/VO/GLSL/宿主恢复/缓存策略不改。
- A现有c894 producer 的async0保留output callback/input cond联合检查、不重复EOS、真实5s活跃等待guard、generation/flush/fault；未改FFmpeg源，仍需用同一新producer完整重建八库而非替换libmpv。
- Host编译实际源scope及configure函数，测试P5/P8/SDR/BL-only/EL legacy，interleaved/dual-track P7真正set1与timer，旧SDK、错误readonly/worker/set、非硬解；保留既有真实wrapper/timer/host recovery及全部DV测试。不是设备证明。

下一轮需同视频同起点、窗口记录 source PTS/实际unique Surface acquire和render、显示估计、decoder/VO drop（若可观察）、OHCodec wait counters，P5 60/25、P8.1/SDR及至少一普通EOF，再P7 MEL/FEL240+完整正常EOS及FEL NLQ。未经确认不安装或发布。
