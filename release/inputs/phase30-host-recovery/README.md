# Phase30 历史 mpv 派生输入

`host-recovery-input.json` 和 `host-recovery-static-validation.json` 从 Player 提交 `6613080a8449a4bc61e4c345b96a455dd5e914ce` 的 `release/inputs/004-normal-core/provenance/` 原样迁出。它们只绑定历史 mpv 的源重放、公开 API 合同、宿主音频回归及其原 SDK，不绑定 [当前无 Samba 的 FFmpeg 运行库](../004-normal-core/README.md)。
