# Spec 024 · WebDAV HTTPS 源专属证书信任

用户在新播放器间接回退 MPV 时遇到自签名证书验证失败。旧 libmpv 的 TLS 默认验证关闭；新 FFmpeg9/libmpv 默认开启。不得倒退安全默认值。

- 仅明确批准的来源可提供可选 `WebDavHttpsTrust`，普通媒体路径不变、旧调用兼容。用户批准和 PEM 安全存储归消费者，不自动接受服务端证书。
- 首期只接受配置的 RFC1918 IPv4 HTTPS origin 的直接 `.mkv`，单一 app 私有内容寻址 PEM 与证书身份。使用 TLS 验证、指定 PEM 和 peerName，拒绝重定向、动态外部媒体、非 Matroska 和非选定 origin。错误/失效/不支持均失败关闭。
- 新媒体的 TLS 设置必须是 per-file，限制旧受限媒体的外部命令直至匹配当前普通媒体已加载；不改变现有硬件、RPU、FEL、资源及普通播放策略。
- CA-file/verifyhost 单独不足以精确绑定 leaf（同 CN 下由批准 CA 签发的不同证书可通过）。必须核验批准的 PEM/DER 双 SHA-256，标准 TLS 验证后核对实际收到的 peer leaf DER 摘要，旧后端缺少此能力则失败关闭。禁止任意 URL、未批准证书或代理绕过。
- 验收：纯参数/真实源码回归、同上游 FFmpeg9.1 GnuTLS 环回正反例、实际 HAR/消费者构建、用户另授权目标设备及证书信任配置。宿主成功不替代设备验收。

## 独立直接格式扩展候选

正式主线已有的来源专属 exact leaf DER TLS 验证保持不变。现独立扩展受控直接单文件 `.mkv`（matroska）、`.mp4`/`.mov`（mov）、`.ts`（mpegts），实际 runtime 必须有相应 demuxer；MOV 强制 `enable_drefs=0,use_absolute_path=0`，所有格式显式禁 subordinate I/O、playlist、redirect/HTTP 降级、外部媒体；拒绝未知后缀或任意请求选项。保持真实 exact-origin/PEM+DER/peerName、旧 backend 拒绝及正常媒体替换清理，公开 trust shape 不变。B 宿主实际参数及 source 负例，A 所属项目真实固定 FF9/GnuTLS 合成 HTTPS Range/seek、伪装 playlist/MOV dref/替代证书/redirect 负例，实际目标 HAR/C/设备则分离；本候选未获合并/安装授权，现阶段不得当成实际支持已验收。


## 来源级证书验证例外（独立候选）

- 用户必须自行对精确来源选择 `MediaSource.webDavHttpsPolicy: {mode: 'ignore_certificate', origin}`；与批准证书的 `webDavHttpsTrust` 互斥。缺省普通严格验证；例外不是身份认证，不自动启用。
- 原生仅 RFC1918 IPv4 HTTPS 直接 MKV/MP4/MOV/TS、固定解复用器和 allowlist；禁止外部媒体/引用、代理、重定向、协议降级及跨来源；仅本次 loadfile 局部 `tls-verify=no`，独立 A `vidall_https_ignore_origin` actual HTTP/TLS AVOption 必须存在，否则失败，不能回退通用不安全选项。切回普通媒体仅在对应 FILE_LOADED 后解除保护。
- 待实际 A #26 FF9/GnuTLS 的合成 Range、复用和重定向负例、B 宿主/NAPI 与实际新 SDK/HAR 合同、C 消费验证；未执行设备验证，不宣称正式发布。

实际 A #26 exact 349c9bc 提供 FFmpeg9/GnuTLS 合成宿主 proof run 52665164559 / artifact 18205761106，既有 leaf pin 回归与新私有来源例外非零 Range、同/跨来源重定向和复用、明文/代理负例全部通过；真实 ARM64 candidate run 52665164586 / artifact 18205941686 及下载复核通过，现绑定该候选。B 独立消费和真实 HAR、C 集成/设备仍须后续验证，不提前合并发布。
