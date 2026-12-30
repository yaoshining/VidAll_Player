# Plan 024

1. 锁定实际 B merged main、A producer 及当前 TLS backend。确认 mpv/FFmpeg 新旧默认和 per-file 参数能力。
2. 增加可选类型、NAPI 兼容扩展、窄 native 参数/文件身份验证、受限媒体属性/外挂保护。保留正常调用和加载、EOF、硬件 observation 真实源码回归。
3. 宿主测试覆盖未知/错误 origin、注入、旧接口与替换；与 A 线联动精确 GnuTLS leaf DER pin option；真实固定 FFmpeg9.1/GnuTLS host 验证 CA/name、同 CN 签发替代 leaf、同 key 重新签发、重定向，复核 TLS 仍开启；不支持 pin 的旧后端必须拒绝 typed route。
4. 独立候选 HAR 及消费者确认 API 和真实受控设备，不扰动已交付 Dolby 版本。消费 app 单独实现来源显式批准证书、不可覆写内容寻址保存与撤销。
5. 不合并或安装，除非当前证据和用户授权满足。

## 独立直接格式扩展候选

正式主线已有的来源专属 exact leaf DER TLS 验证保持不变。现独立扩展受控直接单文件 `.mkv`（matroska）、`.mp4`/`.mov`（mov）、`.ts`（mpegts），实际 runtime 必须有相应 demuxer；MOV 强制 `enable_drefs=0,use_absolute_path=0`，所有格式显式禁 subordinate I/O、playlist、redirect/HTTP 降级、外部媒体；拒绝未知后缀或任意请求选项。保持真实 exact-origin/PEM+DER/peerName、旧 backend 拒绝及正常媒体替换清理，公开 trust shape 不变。B 宿主实际参数及 source 负例，A 所属项目真实固定 FF9/GnuTLS 合成 HTTPS Range/seek、伪装 playlist/MOV dref/替代证书/redirect 负例，实际目标 HAR/C/设备则分离；本候选未获合并/安装授权，现阶段不得当成实际支持已验收。


## 来源级证书验证例外（独立候选）

- 用户必须自行对精确来源选择 `MediaSource.webDavHttpsPolicy: {mode: 'ignore_certificate', origin}`；与批准证书的 `webDavHttpsTrust` 互斥。缺省普通严格验证；例外不是身份认证，不自动启用。
- 原生仅 RFC1918 IPv4 HTTPS 直接 MKV/MP4/MOV/TS、固定解复用器和 allowlist；禁止外部媒体/引用、代理、重定向、协议降级及跨来源；仅本次 loadfile 局部 `tls-verify=no`，独立 A `vidall_https_ignore_origin` actual HTTP/TLS AVOption 必须存在，否则失败，不能回退通用不安全选项。切回普通媒体仅在对应 FILE_LOADED 后解除保护。
- 待实际 A #26 FF9/GnuTLS 的合成 Range、复用和重定向负例、B 宿主/NAPI 与实际新 SDK/HAR 合同、C 消费验证；未执行设备验证，不宣称正式发布。

实际 A #26 exact 349c9bc 提供 FFmpeg9/GnuTLS 合成宿主 proof run 52665164559 / artifact 18205761106，既有 leaf pin 回归与新私有来源例外非零 Range、同/跨来源重定向和复用、明文/代理负例全部通过；真实 ARM64 candidate run 52665164586 / artifact 18205941686 及下载复核通过，现绑定该候选。B 独立消费和真实 HAR、C 集成/设备仍须后续验证，不提前合并发布。
