# Spec 024 · WebDAV HTTPS 源专属证书信任

用户在新播放器间接回退 MPV 时遇到自签名证书验证失败。旧 libmpv 的 TLS 默认验证关闭；新 FFmpeg9/libmpv 默认开启。不得倒退安全默认值。

- 仅明确批准的来源可提供可选 `WebDavHttpsTrust`，普通媒体路径不变、旧调用兼容。用户批准和 PEM 安全存储归消费者，不自动接受服务端证书。
- 首期只接受配置的 RFC1918 IPv4 HTTPS origin 的直接 `.mkv`，单一 app 私有内容寻址 PEM 与证书身份。使用 TLS 验证、指定 PEM 和 peerName，拒绝重定向、动态外部媒体、非 Matroska 和非选定 origin。错误/失效/不支持均失败关闭。
- 新媒体的 TLS 设置必须是 per-file，限制旧受限媒体的外部命令直至匹配当前普通媒体已加载；不改变现有硬件、RPU、FEL、资源及普通播放策略。
- CA-file/verifyhost 单独不足以精确绑定 leaf（同 CN 下由批准 CA 签发的不同证书可通过）。必须核验批准的 PEM/DER 双 SHA-256，标准 TLS 验证后核对实际收到的 peer leaf DER 摘要，旧后端缺少此能力则失败关闭。禁止任意 URL、未批准证书或代理绕过。
- 验收：纯参数/真实源码回归、同上游 FFmpeg9.1 GnuTLS 环回正反例、实际 HAR/消费者构建、用户另授权目标设备及证书信任配置。宿主成功不替代设备验收。
