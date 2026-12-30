// 此文件是候选 SDK 的唯一消费者入口；内部桥接与原生实现不属于公开 API。
export { createPlayer, VidAllPlayer } from './src/main/ets/public/player';
export { XComponentSurfaceAdapter, VidAllPlayerSurfaceTarget } from './src/main/ets/xcomponent/surfaceAdapter';
export {
  AudioParams,
  DolbyVisionObservation,
  ExternalAudio,
  ExternalSubtitle,
  FrameData,
  MediaSource,
  PlayerError,
  PlayerLoadIdentity,
  PlayerEvent,
  PlayerEventType,
  PlayerLog,
  PlayerOptions,
  PlayerState,
  PlayerSurface,
  PlayerTrack,
  PlayerTrackKind,
  ProxyLeaseStatus,
  VideoParams,
  WebDavHttpsTrust,
  WebDavHttpsPolicy
} from './src/main/ets/public/types';

export { DiagnosticStatus, DiagnosticField, PlayerDiagnosticsFields, PlayerDiagnosticsSnapshot } from './src/main/ets/public/diagnostics';

export { initializePlayerRuntime, getPlayerRuntimeStatus, onPlayerTerminal, onPlayerFault, PlayerRuntimeOptions, PlayerRuntimeStatus, DolbyVisionCapabilities, PlayerRecoveryStatus, PlayerTerminalInfo, PlayerFaultAttribution, PlayerFaultInfo } from './src/main/ets/public/runtime';
