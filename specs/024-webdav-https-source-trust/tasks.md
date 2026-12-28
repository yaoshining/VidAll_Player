# Tasks 024

- [x] 确认实际旧 mpv 默认 TLS 不验证而新 FFmpeg9 默认验证；目标 producer GnuTLS=1 / libcurl=0 源及 manifest 证据。
- [x] 在独立源码实施可选 per-file typed trust、源与证书文件验证、后端/外部媒体限制，宿主实际参数与 Load/EOF 回归通过（主机 GCC 替身，非设备）。
- [ ] 固定 FFmpeg9.1 GnuTLS 真实托管构建和 TLS 环回正反例、完整 CI 审查。
- [ ] 实际新 HAR/消费者构建及授权设备验收。
- [ ] 消费者来源证书批准/撤销 UX 与切源回归（独立 C 线）。
