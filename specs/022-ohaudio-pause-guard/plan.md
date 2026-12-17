# 实现计划

通过实际 ELF 导入、派生源码和 SDK 状态枚举定位问题。补丁置于 Player 的 Phase30 mpv 补丁目录；用分支 iMac 与 PR 宿主门禁验证原始回放和修复候选，不把候选混进当前运行库清单。若取得经校验的完整 Phase30 A mpv 静态依赖闭包，则用现行无 Samba FFmpeg SDK 作为只读依赖重建 mpv、复核 ABI 与许可证、更新当前 mpv 的来源清单并由 iMac 重打 HAR。未取得闭包时，提交待审的源码候选并明确 HAR 未包含修复。

宪章检查：无应用 UI/公开类型/权限变更；复用现有 `GetCurrentState` 与 renderer 代锁，不引入更高 API 依赖。Flush/Start/恢复停流与关闭顺序保持现状。平台自身异步状态可能在查询后变化；保留平台返回值，不用重试掩盖错误。
