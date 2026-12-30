# Tasks 024

- [x] 确认实际旧 mpv 默认 TLS 不验证而新 FFmpeg9 默认验证；目标 producer GnuTLS=1 / libcurl=0 源及 manifest 证据。
- [x] 在独立源码实施可选 per-file typed trust、源与证书文件验证、后端/外部媒体限制，宿主实际参数与 Load/EOF 回归通过（主机 GCC 替身，非设备）。
- [x] 真实合成对照证实 CA/name 单独允许同 CN 的签发替代证书；旧 producer 不可启用精确批准入口。 
- [ ] A 修复并验证精确 DER leaf pin，B 绑定双摘要及现有安全验证，针对修正 producer 重新执行真实 GnuTLS 托管/目标构建。
- [ ] 实际新 HAR/消费者构建及授权设备验收。
- [ ] 消费者来源证书批准/撤销 UX 与切源回归（独立 C 线）。

## 独立直接格式扩展候选

正式主线已有的来源专属 exact leaf DER TLS 验证保持不变。现独立扩展受控直接单文件 `.mkv`（matroska）、`.mp4`/`.mov`（mov）、`.ts`（mpegts），实际 runtime 必须有相应 demuxer；MOV 强制 `enable_drefs=0,use_absolute_path=0`，所有格式显式禁 subordinate I/O、playlist、redirect/HTTP 降级、外部媒体；拒绝未知后缀或任意请求选项。保持真实 exact-origin/PEM+DER/peerName、旧 backend 拒绝及正常媒体替换清理，公开 trust shape 不变。B 宿主实际参数及 source 负例，A 所属项目真实固定 FF9/GnuTLS 合成 HTTPS Range/seek、伪装 playlist/MOV dref/替代证书/redirect 负例，实际目标 HAR/C/设备则分离；本候选未获合并/安装授权，现阶段不得当成实际支持已验收。


## 来源级证书验证例外（独立候选）

- 用户必须自行对精确来源选择 `MediaSource.webDavHttpsPolicy: {mode: 'ignore_certificate', origin}`；与批准证书的 `webDavHttpsTrust` 互斥。缺省普通严格验证；例外不是身份认证，不自动启用。
- 原生仅 RFC1918 IPv4 HTTPS 直接 MKV/MP4/MOV/TS、固定解复用器和 allowlist；禁止外部媒体/引用、代理、重定向、协议降级及跨来源；仅本次 loadfile 局部 `tls-verify=no`，独立 A `vidall_https_ignore_origin` actual HTTP/TLS AVOption 必须存在，否则失败，不能回退通用不安全选项。切回普通媒体仅在对应 FILE_LOADED 后解除保护。
- 待实际 A #26 FF9/GnuTLS 的合成 Range、复用和重定向负例、B 宿主/NAPI 与实际新 SDK/HAR 合同、C 消费验证；未执行设备验证，不宣称正式发布。

实际 A #26 exact 349c9bc 提供 FFmpeg9/GnuTLS 合成宿主 proof run 52665164559 / artifact 18205761106，既有 leaf pin 回归与新私有来源例外非零 Range、同/跨来源重定向和复用、明文/代理负例全部通过；真实 ARM64 candidate run 52665164586 / artifact 18205941686 及下载复核通过，现绑定该候选。B 独立消费和真实 HAR、C 集成/设备仍须后续验证，不提前合并发布。
