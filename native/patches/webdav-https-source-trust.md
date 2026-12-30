# WebDAV 私有 HTTPS 源证书信任（独立候选）

旧 mpv OHOS 0.41 的 FFmpeg 流默认不验证 TLS；当前 mpv 0.42/FFmpeg 9.1（libavformat 63）默认验证。部分 LAN NAS 只提供自签名、无 IP SAN 的证书，严格验证失败属于正确的默认行为。此候选不恢复全局不验证、不降级 HTTP，也不自动登记证书。

## 消费者交接

`MediaSource.webDavHttpsTrust?: WebDavHttpsTrust` 只适用于已明确批准的 WebDAV 来源、直接 HTTPS `.mkv`、`.mp4`、`.mov` 或 `.ts` 文件。首期仅支持 RFC1918 IPv4 字面量及明确端口（默认 443）；域名、IPv6、公网、查询/片段、userinfo、HLS/DASH、重定向、网络 sidecar/外挂媒体均不接受。普通媒体不带此字段，原接口兼容。

业务 app 必须先通过明确用户批准登记**具体来源**的证书指纹和 peerName；本组件不获取、不自动信任任何远端证书，也不接触用户证书密钥。业务 app 将批准证书转换为单一 PEM，计算实际 PEM bytes 的 lowercase SHA-256 和用户批准的精确 DER bytes SHA-256（指纹），在应用 Context.filesDir 下创建 `vidall-webdav-trust/<pemSha256>.pem` 内容寻址文件，保持 app 私有权限、原子写入且同一内容地址永不覆写，在播放和重连期间保留。路径目前只接受 `/data/storage/el2/base/haps/<module>/files/...` 或 `/data/storage/el2/base/files/...`，不跟随符号链接。若系统路径无法以相同绝对路径解析，失败关闭，待设备证据后扩展。

调用示例（值为合成示例，不是真实来源或证书）：

```ts
const source: MediaSource = {
  kind: 'https',
  uri: 'https://192.168.1.20:5006/media/example.mkv',
  webDavHttpsTrust: {
    origin: 'https://192.168.1.20:5006',
    certificatePemPath: context.filesDir + '/vidall-webdav-trust/' + approvedPemSHA256 + '.pem',
    certificatePemSha256: approvedPemSHA256,
    certificateDerSha256: approvedDerSHA256,
    peerName: approvedCertificatePeerName
  }
};
await player.load(source);
```

`peerName` 只能由已批准证书的主题/SAN 或用户明确选择的证书身份提供，不从任意媒体 URI 猜测。对于 CN-only 自签名证书，在指定 PEM 信任锚的同时使用 FFmpeg 的 `verifyhost`，保留 `tls-verify=yes`。仅 PEM 信任锚无法拒绝同 CN、由批准 CA 签发的不同 leaf；实际合成对照已证明这一限制。因此必须使用仅 GnuTLS 新后端支持的 `vidall_peer_cert_sha256`，在标准链和名称验证之后、返回可用 TLS 连接之前比对真实收到的 leaf DER SHA-256。B 原生独立核对 PEM 原字节和其中 DER 的两个摘要；错误链、名称或 leaf 变更均失败，不自动接受证书更新。此能力不等同 SPKI pin；即使使用同一 key 重新签发的 leaf 也必须重新批准。缺少精确 option 的旧 core 整条 typed route 关闭。用户撤销批准后不再传此项。

## 实现边界

实际当前 producer 的 `evidence/config.h` 为 `CONFIG_GNUTLS=1`、TLS protocol=1，mpv `HAVE_LIBCURL=0`；运行时检查 libavformat 63、GnuTLS 配置及实际 TLS/HTTP AVOptions（含精确 leaf SHA-256 option）；未补丁 core 不具备可用能力。原生层验证精确 origin、私有 IPv4、单一合法 PEM 文件和 SHA-256；仅校验后的原始 HTTPS URI 生成内部 lavf 前缀，禁止调用方提供任意协议。每媒体 `loadfile` 的 file-local options 设置 TLS 验证、指定 PEM、verifyhost、精确 leaf DER SHA-256、`max_redirects=0`、`protocol_whitelist=https,tls,tcp`、空 proxy 和固定 suffix→demuxer：MKV→Matroska、MP4/MOV→mov、TS→mpegts。强制显式格式并清空既有任意 demuxer 参数，MOV 明确 `enable_drefs=0,use_absolute_path=0`；实际 runtime 必须支持对应 demuxer 及 MOV 两个布尔参数，否则拒绝。`access-references=no`、禁用 YTDL 和自动外挂媒体；不允许任意通用属性覆盖安全参数，既有播放控制可用。受限媒体切换到普通媒体时只在匹配其真实加载代及条目 FILE_LOADED 后解除外部控制限制；信任选项由 mpv per-file 机制恢复，不修改全局 TLS 配置。身份失败、旧 backend、证书变化均不回退到非验证模式。

已有 HTTP headers 路径保持兼容（受限媒体检查允许字段和控制符；不把 Authorization 值加入新的 options 命令）。不引入新日志或对外媒体数据。业务 app 必须从已批准 FileSource 配置解析来源，不根据 URL 猜测信任，并保留凭据隔离；旧的无校验 WebDAV HTTP 请求不应被此 API 隐式授权。

## 验证

宿主真实源测试覆盖直接媒体/origin/路径/option 注入、旧接口、替换加载与外部命令保护。A 所属项目独立托管构建从固定 FFmpeg 9.1 源使用同 GnuTLS 后端；B 不构建 producer。旧系统 backend 仅用于能力拒绝和信任锚对照，环回生成 CN-only 自签名证书、错误同 CN 证书、重定向与严格无证书反例。宿主结果不替代 HarmonyOS 真实 HAR/设备验收；本精确 leaf 绑定需要独立 A producer 修复；不合并、不自动安装，不使用用户证书或真实视频。

### 独立直接文件兼容候选

保持现有 MediaSource/WebDavHttpsTrust 结构和 DER pin，不增加全局信任、格式自动检测或 HLS/DASH。扩展只针对明确允许的直接单文件后缀（不接受伪装成媒体的 playlist/redirect/外部引用）；格式/后缀不一致必须由强制 demuxer 拒绝。A 所属项目须使用实际固定 FFmpeg9/GnuTLS 对受控 HTTPS MKV/MP4/MOV/TS seek/range、伪装 playlist、MOV subordinate dref、重定向/HTTP 降级验证。B 宿主参数与旧后端拒绝结果不等于该实际 fixture 或设备；未验收前不发布/安装、不启用 C 路由。

## 来源级证书验证例外（独立候选）

- 用户必须自行对精确来源选择 `MediaSource.webDavHttpsPolicy: {mode: 'ignore_certificate', origin}`；与批准证书的 `webDavHttpsTrust` 互斥。缺省普通严格验证；例外不是身份认证，不自动启用。
- 原生仅 RFC1918 IPv4 HTTPS 直接 MKV/MP4/MOV/TS、固定解复用器和 allowlist；禁止外部媒体/引用、代理、重定向、协议降级及跨来源；仅本次 loadfile 局部 `tls-verify=no`，独立 A `vidall_https_ignore_origin` actual HTTP/TLS AVOption 必须存在，否则失败，不能回退通用不安全选项。切回普通媒体仅在对应 FILE_LOADED 后解除保护。
- 待实际 A #26 FF9/GnuTLS 的合成 Range、复用和重定向负例、B 宿主/NAPI 与实际新 SDK/HAR 合同、C 消费验证；未执行设备验证，不宣称正式发布。

实际 A #26 exact 349c9bc 提供 FFmpeg9/GnuTLS 合成宿主 proof run 52665164559 / artifact 18205761106，既有 leaf pin 回归与新私有来源例外非零 Range、同/跨来源重定向和复用、明文/代理负例全部通过；真实 ARM64 candidate run 52665164586 / artifact 18205941686 及下载复核通过，现绑定该候选。B 独立消费和真实 HAR、C 集成/设备仍须后续验证，不提前合并发布。
