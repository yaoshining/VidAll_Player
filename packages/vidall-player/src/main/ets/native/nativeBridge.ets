import { assertPlayerRuntimeReady, playerTerminalError, capturePlayerRuntimeGeneration } from '../public/runtime';
import { PlayerDiagnosticsSnapshot } from '../public/diagnostics';
import { util } from '@kit.ArkTS';
import nativeSession, { NativeFrameData, NativePlayerEvent, NativeSessionResult } from 'libvidall_player_native.so';
import { MediaSource, PlayerSurface, PlayerLoadIdentity } from '../public/types';
import { PlayerFailure } from '../internal/playerFailure';

export interface DirectSmbCapability {
  available: boolean;
  evidenceId?: string;
}

export interface NativeBridgeEvent {
  type: 'state' | 'fileEnd' | 'error' | 'videoParams' | 'audioParams' | 'tracks' | 'subtitleText' | 'position';
  message: string;
  eventEpoch: number;
  sequence: number;
  surfaceGeneration: number;
}

// Internal-only contract. System handles stay inside the native implementation.
export interface FrameData {
  width: number;
  height: number;
  data: ArrayBuffer;
}

export interface NativePlayerBridge {
  getDirectSmbCapability(): Promise<DirectSmbCapability>;
  attachSurface(surface: PlayerSurface): Promise<void>;
  resizeSurface(surface: PlayerSurface): Promise<void>;
  detachSurface(generation: number): Promise<void>;
  load(source: MediaSource, generation?: number, onIdentity?: (identity: PlayerLoadIdentity) => void): Promise<void>;
  play(): Promise<void>;
  pause(): Promise<void>;
  stop(): Promise<void>;
  seekRelative(seconds: number): Promise<void>;
  seekPercent(percent: number): Promise<void>;
  setRate(rate: number): Promise<void>;
  setPropertyString(property: string, value: string): Promise<void>;
  setAudioFilter(filter: string): Promise<void>;
  setVolume(volume: number): Promise<void>;
  selectTrack(kind: 'audio' | 'subtitle', trackId: number): Promise<void>;
  addExternalAudio(uri: string): Promise<void>;
  addExternalSubtitle(uri: string): Promise<void>;
  release(): Promise<void>;
  subscribe(listener: (event: NativeBridgeEvent) => void): () => void;
  getDiagnostics(): Promise<PlayerDiagnosticsSnapshot>;
  getFrameData(): FrameData | null;
}

function nativeFailure(result: NativeSessionResult): PlayerFailure {
  const eventFailure = result.code === 'PLAYER_EVENT_QUEUE_FULL' || result.code === 'CALLBACK_RESOURCE_LIMIT';
  const backendUnavailable = result.code === 'RENDER_BACKEND_UNAVAILABLE';
  const renderFailure = result.code === 'SURFACE_UNAVAILABLE' || backendUnavailable;
  const inputFailure = result.code === 'INPUT_INVALID';
  const released = result.code === 'RELEASED';
  const tlsTrustFailure = result.code === 'WEBDAV_TLS_TRUST_INVALID' || result.code === 'WEBDAV_TLS_TRUST_UNAVAILABLE' || result.code === 'WEBDAV_TLS_SOURCE_RESTRICTED' || result.code === 'WEBDAV_TLS_SOURCE_PENDING';
  return new PlayerFailure({
    domain: tlsTrustFailure ? 'security' : (renderFailure ? 'render' : (inputFailure ? 'input' : (released ? 'lifecycle' : 'native'))),
    code: result.code,
    message: tlsTrustFailure ? '当前 WebDAV HTTPS 信任证书、媒体范围或安全约束不符合要求。请检查来源证书配置。' : eventFailure ? '播放器事件处理失败，请释放会话后重新打开视频。' : backendUnavailable ? '当前设备没有可用的 MPV 渲染后端。' :
      (renderFailure ? '当前没有可用的 XComponent 画面。' :
      (inputFailure ? '原生播放器参数无效。' :
        (released ? '播放器会话已释放。' : 'libmpv 原生操作失败。'))),
    retryable: false,
    context: {}
  });
}

// 将 MediaSource.headers 转换为 mpv `http-header-fields` 选项接受的逗号分隔 "Key: Value" 列表；
// 之前 headers（含 WebDAV Authorization）被计算出来后从未转发给原生层，导致鉴权头静默丢失，
// WebDAV 等需要认证的网络源会因 401/403 而无法渲染播放。
// 已知限制：mpv 该选项以英文逗号分隔字段，若 header 值本身含逗号会被误拆分；当前鉴权场景
// （Base64 Basic Authorization）不含逗号，暂不做转义处理。SMB 不构造 HTTP 头。
function buildHttpHeaderFieldsOption(headers: Record<string, string> | undefined): string {
  if (headers === undefined) {
    return '';
  }
  const fields: string[] = [];
  const keys = Object.keys(headers);
  for (let index = 0; index < keys.length; index++) {
    const key = keys[index];
    const value = headers[key];
    if (key.length > 0 && value !== undefined && value.length > 0) {
      fields.push(`${key}: ${value}`);
    }
  }
  return fields.join(',');
}

export interface SmbCredentials {
  username: string;
  password: string;
}

// 保持 MediaSource 的 Basic Authorization 契约；解码后的凭据仅送进原生 libsmb2，
// 不进入 mpv。未提供有效 Basic 时由原生层尝试 URI userinfo 或匿名连接。
export function extractSmbCredentials(source: MediaSource): SmbCredentials {
  const empty: SmbCredentials = { username: '', password: '' };
  if (source.kind !== 'smb' || source.headers === undefined) {
    return empty;
  }
  const keys = Object.keys(source.headers);
  let authorization: string | undefined;
  for (let index = 0; index < keys.length; index++) {
    if (keys[index].toLowerCase() === 'authorization') {
      authorization = source.headers[keys[index]];
      break;
    }
  }
  if (authorization === undefined || authorization.substring(0, 6).toLowerCase() !== 'basic ') {
    return empty;
  }
  try {
    const decodedBytes = new util.Base64Helper().decodeSync(authorization.substring('Basic '.length));
    const decoded = new util.TextDecoder('utf-8').decodeToString(decodedBytes);
    const separatorIndex = decoded.indexOf(':');
    if (separatorIndex < 0) {
      return empty;
    }
    const credentials: SmbCredentials = {
      username: decoded.substring(0, separatorIndex),
      password: decoded.substring(separatorIndex + 1)
    };
    return credentials;
  } catch (_) {
    return empty;
  }
}

class HarNativePlayerBridge implements NativePlayerBridge {
  private readonly runtimeGeneration: number;
  private readonly compatible: boolean;
  private handle: number = 0;
  private loadGeneration: number = 0;
  private readonly ready: Promise<number>;
  private released: boolean = false;
  private readonly listeners: Array<(event: NativeBridgeEvent) => void> = [];

  constructor(result: Promise<NativeSessionResult>, generation: number, compatible: boolean) {
    this.runtimeGeneration = generation;
    this.compatible = compatible;
    this.ready = result.then(async (created: NativeSessionResult): Promise<number> => {
      assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
      if (!created.ok || created.handle <= 0) throw nativeFailure(created);
      this.handle = created.handle;
      try {
        this.requireResult(nativeSession.setEventCallback(this.handle, (event: NativePlayerEvent): void => {
        if (this.released || playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) return;
        const listeners = this.listeners.slice();
        for (let index = 0; index < listeners.length; index++) {
          try { listeners[index](event); } catch (_) { console.error('VidAllPlayer: native event listener failed'); }
        }
        }));
      } catch (error) {
        // 非终局的半创建失败由真正的 native release 回收；终局保留整个对象。
        if (playerTerminalError(this.runtimeGeneration, this.compatible) === undefined) await nativeSession.releaseSession(this.handle);
        throw error as Error;
      }
      return this.handle;
    });
    // 保留原始拒绝给后续命令消费，同时防止尚未发命令时出现未处理拒绝。
    this.ready.catch(() => {});
  }

  getDirectSmbCapability(): Promise<DirectSmbCapability> {
    const capability: DirectSmbCapability = { available: false };
    return Promise.resolve(capability);
  }

  attachSurface(surface: PlayerSurface): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.attachSurface(handle, surface.componentId, surface.generation, surface.width, surface.height));
  }

  resizeSurface(surface: PlayerSurface): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.resizeSurface(handle, surface.componentId, surface.generation, surface.width, surface.height));
  }

  detachSurface(generation: number): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.detachSurface(handle, generation));
  }

  load(source: MediaSource, requestedGeneration?: number,
    onIdentity?: (identity: PlayerLoadIdentity) => void): Promise<void> {
    const credentials = extractSmbCredentials(source);
    const uri = source.uri;
    const headers = source.kind === 'smb' ? '' : buildHttpHeaderFieldsOption(source.headers);
    // 调用方可在异步初始化期间修改 source；保留本次实际加载发起时的独立信任字段。
    const sourceTrust = source.webDavHttpsTrust;
    const trustOrigin = sourceTrust?.origin;
    const trustPemPath = sourceTrust?.certificatePemPath;
    const trustPemSha = sourceTrust?.certificatePemSha256;
    const trustDerSha = sourceTrust?.certificateDerSha256;
    const trustPeer = sourceTrust?.peerName;
    const sourcePolicy = source.webDavHttpsPolicy;
    const policyMode = sourcePolicy?.mode;
    const policyOrigin = sourcePolicy?.origin;
    if (sourceTrust !== undefined && sourcePolicy !== undefined) {
      return Promise.reject(nativeFailure({ ok: false, handle: 0, code: 'WEBDAV_TLS_TRUST_INVALID' }));
    }
    return this.run((handle: number): Promise<NativeSessionResult> => {
      const generation = requestedGeneration ?? this.loadGeneration + 1;
      if (!Number.isSafeInteger(generation) || generation <= this.loadGeneration) {
        throw nativeFailure({ ok: false, handle, code: 'INPUT_INVALID' });
      }
      this.loadGeneration = generation;
      // 先同步绑定本次调用的媒体身份，再让原生开始任何加载工作。
      if (onIdentity !== undefined) {
        try { onIdentity({ sessionId: handle.toString(), loadGeneration: generation.toString() }); }
        catch (_) {
          throw new PlayerFailure({ domain: 'lifecycle', code: 'LOAD_IDENTITY_REJECTED',
            message: '无法登记本次播放。', retryable: false, context: {} });
        }
      }
      assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
      if (this.released) throw nativeFailure({ ok: false, handle, code: 'RELEASED' });
      if (sourcePolicy !== undefined) {
        return nativeSession.load(handle, uri, headers, credentials.username, credentials.password, generation,
          policyMode ?? '', policyOrigin ?? '');
      }
      if (sourceTrust !== undefined) {
        return nativeSession.load(handle, uri, headers, credentials.username, credentials.password, generation,
          trustOrigin ?? '', trustPemPath ?? '', trustPemSha ?? '', trustDerSha ?? '', trustPeer ?? '');
      }
      return nativeSession.load(handle, uri, headers, credentials.username, credentials.password, generation);
    });
  }

  play(): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.play(handle));
  }

  pause(): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.pause(handle));
  }

  stop(): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.stop(handle));
  }

  seekRelative(seconds: number): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.seekRelative(handle, seconds));
  }

  seekPercent(percent: number): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.seekPercent(handle, percent));
  }

  setRate(rate: number): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.setRate(handle, rate));
  }

  setPropertyString(property: string, value: string): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.setPropertyString(handle, property, value));
  }

  setAudioFilter(filter: string): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.setAudioFilter(handle, filter));
  }

  setVolume(volume: number): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.setVolume(handle, volume));
  }

  selectTrack(kind: 'audio' | 'subtitle', trackId: number): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.selectTrack(handle, kind, trackId));
  }

  addExternalAudio(uri: string): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.addExternalAudio(handle, uri));
  }

  addExternalSubtitle(uri: string): Promise<void> {
    return this.run((handle: number): Promise<NativeSessionResult> => nativeSession.addExternalSubtitle(handle, uri));
  }

  async release(): Promise<void> {
    const fatal = playerTerminalError(this.runtimeGeneration, this.compatible);
    if (fatal !== undefined) throw fatal;
    if (this.released) return;
    const handle = await this.ready;
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    const result: NativeSessionResult = await nativeSession.releaseSession(handle);
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    if (!result.ok && result.code !== 'ALREADY_RELEASED') throw nativeFailure(result);
    this.released = true;
    this.listeners.splice(0, this.listeners.length);
  }

  subscribe(listener: (event: NativeBridgeEvent) => void): () => void {
    this.listeners.push(listener);
    return (): void => {
      const index = this.listeners.indexOf(listener);
      if (index >= 0) {
        this.listeners.splice(index, 1);
      }
    };
  }

  async getDiagnostics(): Promise<PlayerDiagnosticsSnapshot> {
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    await this.ready;
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    if (this.released) throw new Error('DIAGNOSTICS_RELEASED');
    const encoded: string = await nativeSession.getDiagnostics(this.handle);
    return JSON.parse(encoded) as PlayerDiagnosticsSnapshot;
  }

  getFrameData(): FrameData | null {
    if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined || this.handle === 0 || this.released) return null;
    const result: NativeFrameData | null = nativeSession.getFrameData(this.handle);
    if (result === null || result === undefined) {
      return null;
    }
    const frameData: FrameData = {
      width: result.width,
      height: result.height,
      data: result.data
    };
    return frameData;
  }

  private async run(operation: (handle: number) => Promise<NativeSessionResult>): Promise<void> {
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    const handle = await this.ready;
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    if (this.released) throw nativeFailure({ ok: false, handle, code: 'RELEASED' });
    const result: NativeSessionResult = await operation(handle);
    assertPlayerRuntimeReady(this.runtimeGeneration, this.compatible);
    if (!result.ok) throw nativeFailure(result);
  }

  private requireResult(result: NativeSessionResult): void {
    if (!result.ok) {
      throw nativeFailure(result);
    }
  }
}

// PlayerOptions.hardwareDecoding → mpv hwdec 选项值映射。
// - 'auto'（默认）：优先 OHOS ohcodec 硬件解码，失败回退软件解码
// - 'disabled'：强制软件解码
// undefined 时传空串，native 层保留 mpv 默认行为（软件解码）；但调用方经
// resolveHardwareDecoding() 已把 undefined 归一为 'auto'，所以空串仅作兜底。
function resolveHardwareDecoding(mode: 'auto' | 'disabled' | undefined): string {
  if (mode === 'disabled') {
    return 'no';
  }
  // 用 'auto'：GL 渲染路径下 mpv 会自动选择 ohcodec 硬件解码后端
  // （需要 compatible GL context，已在 RenderLoop 中创建 EGL context 满足该前提）；
  // 硬解失败时 mpv 自动回退软件解码。
  return 'auto';
}

// PlayerOptions.hdrToneMapping → mpv "tone-mapping" 选项值映射（issue #66）。
// 缺省与非法值均回退 'bt.2390'：渲染 API 后端（vo_gpu）确定性支持、且 mpv "auto"
// 对 HDR 也最终解析到 bt.2390，显式缺省保证兜底路径不依赖平台 auto 猜测。
export function resolveHdrToneMapping(mode: string | undefined): string {
  if (mode === 'auto' || mode === 'mobius' || mode === 'reinhard' || mode === 'hable' ||
    mode === 'gamma' || mode === 'linear' || mode === 'clip') {
    return mode;
  }
  // 'bt.2390' 与缺省/非法值均落到默认曲线。
  return 'bt.2390';
}

// PlayerOptions.hdrComputePeak → mpv "hdr-compute-peak" 选项值映射（issue #66）。
// enabled→yes、disabled→no、缺省与非法值→auto（mpv 在支持 compute 时启用，否则优雅降级）。
export function resolveHdrComputePeak(mode: string | undefined): string {
  if (mode === 'enabled') {
    return 'yes';
  }
  if (mode === 'disabled') {
    return 'no';
  }
  return 'auto';
}

export function createNativePlayerBridge(subtitleFontsDir?: string, hardwareDecoding?: 'auto' | 'disabled',
  hdrToneMapping?: 'auto' | 'bt.2390' | 'mobius' | 'reinhard' | 'hable' | 'gamma' | 'linear' | 'clip',
  hdrComputePeak?: 'auto' | 'enabled' | 'disabled',
  playbackMode: 'standard' | 'compatible' = 'standard', capturedGeneration?: number, perfObservation: boolean = false,
  hdrPeakTiming: 'same-frame' | 'delayed' = 'same-frame'): NativePlayerBridge {
  const compatible = playbackMode === 'compatible';
  const generation = capturedGeneration ?? capturePlayerRuntimeGeneration(compatible);
  assertPlayerRuntimeReady(generation, compatible);
  if (playbackMode !== 'standard' && playbackMode !== 'compatible') throw new Error('INVALID_PLAYBACK_MODE');
  if (hdrPeakTiming !== 'same-frame' && hdrPeakTiming !== 'delayed') throw new Error('INVALID_HDR_PEAK_TIMING');
  return new HarNativePlayerBridge(nativeSession.createSession(
    subtitleFontsDir ?? '', playbackMode === 'compatible' ? 'no' : resolveHardwareDecoding(hardwareDecoding),
    resolveHdrToneMapping(hdrToneMapping), resolveHdrComputePeak(hdrComputePeak), playbackMode, generation, perfObservation, hdrPeakTiming), generation, compatible);
}
