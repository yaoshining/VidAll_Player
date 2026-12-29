# Plan 024

1. 锁定实际 B merged main、A producer 及当前 TLS backend。确认 mpv/FFmpeg 新旧默认和 per-file 参数能力。
2. 增加可选类型、NAPI 兼容扩展、窄 native 参数/文件身份验证、受限媒体属性/外挂保护。保留正常调用和加载、EOF、硬件 observation 真实源码回归。
3. 宿主测试覆盖未知/错误 origin、注入、旧接口与替换；与 A 线联动精确 GnuTLS leaf DER pin option；真实固定 FFmpeg9.1/GnuTLS host 验证 CA/name、同 CN 签发替代 leaf、同 key 重新签发、重定向，复核 TLS 仍开启；不支持 pin 的旧后端必须拒绝 typed route。
4. 独立候选 HAR 及消费者确认 API 和真实受控设备，不扰动已交付 Dolby 版本。消费 app 单独实现来源显式批准证书、不可覆写内容寻址保存与撤销。
5. 不合并或安装，除非当前证据和用户授权满足。
