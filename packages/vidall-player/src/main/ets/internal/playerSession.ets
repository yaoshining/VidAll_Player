import { playerTerminalError, onPlayerTerminal, capturePlayerRuntimeGeneration } from '../public/runtime';
import { PlayerDiagnosticsSnapshot } from '../public/diagnostics';
import {
  AudioParams,
  ExternalAudio,
  ExternalSubtitle,
  FrameData,
  MediaSource,
  PlayerLoadIdentity,
  PlayerEvent,
  PlayerOptions,
  PlayerSurface,
  PlayerTrack, PlayerTrackKind,
  VideoParams
} from '../public/types';
import { VidAllPlayer } from '../public/playerContract';
import { CommandQueue } from './commandQueue';
import { validateExternalAudio, validateExternalSubtitle, validateMediaSource } from './inputValidator';
import { NetworkRecoveryController } from './networkRecovery';
import { lifecycleFailure, PlayerFailure } from './playerFailure';
import { ProxyLeaseRecord, ProxyLeaseRegistry } from './proxyLeaseRegistry';
import { redactError } from './redaction';
import { SessionStateMachine } from './stateMachine';
import { parseDolbyVisionObservation } from './dolbyVisionObservation';
import { parseHardwareOutputObservation, stripHardwareOutputSuffix } from './hardwareOutputObservation';
import { createNativePlayerBridge, NativeBridgeEvent, NativePlayerBridge } from '../native/nativeBridge';

export class PlayerSession implements VidAllPlayer {
  private readonly queue: CommandQueue = new CommandQueue();
  private readonly stateMachine: SessionStateMachine = new SessionStateMachine();
  private readonly leases: ProxyLeaseRegistry = new ProxyLeaseRegistry();
  private readonly recovery: NetworkRecoveryController = new NetworkRecoveryController();
  private readonly nativeBridge: NativePlayerBridge;
  private surface?: PlayerSurface;
  private source?: MediaSource;
  private sourceWebDavTrusted: boolean = false;
  private diagnosticsRevision: number = 0;
  private diagnosticsClosed: boolean = false;
  private diagnosticsPending?: Promise<PlayerDiagnosticsSnapshot>;
  private diagnosticsCached?: PlayerDiagnosticsSnapshot;
  private readonly runtimeGeneration: number;
  private readonly compatible: boolean;
  private terminal: boolean = false;
  private eventDeliveryFailure?: PlayerFailure;
  private unsubscribeTerminal?: () => void;

  getDiagnostics(): Promise<PlayerDiagnosticsSnapshot> {
    if (this.eventDeliveryFailure !== undefined) return Promise.reject(this.eventDeliveryFailure);
    const fatal = playerTerminalError(this.runtimeGeneration, this.compatible);
    if (fatal !== undefined) {
      if (this.diagnosticsCached !== undefined) {
        this.diagnosticsCached.freshness = 'cached-terminal';
        return Promise.resolve(this.diagnosticsCached);
      }
      return Promise.reject(fatal);
    }
    if (this.diagnosticsClosed) return Promise.reject(new Error('DIAGNOSTICS_RELEASED'));
    if (this.diagnosticsPending !== undefined) return this.diagnosticsPending;
    const revision = this.diagnosticsRevision;
    const request = new Promise<PlayerDiagnosticsSnapshot>((resolve, reject) => {
      this.queue.enqueue(async () => {
        if (revision !== this.diagnosticsRevision) throw new Error('DIAGNOSTICS_STALE');
        const snapshot = await this.nativeBridge.getDiagnostics();
        if (revision !== this.diagnosticsRevision || this.diagnosticsClosed) throw new Error('DIAGNOSTICS_STALE');
        if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
        this.diagnosticsCached = snapshot;
        resolve(snapshot);
      }).catch((error: Error) => {
        const terminalError = playerTerminalError(this.runtimeGeneration, this.compatible);
        reject(terminalError ?? (revision !== this.diagnosticsRevision ? new Error('DIAGNOSTICS_STALE') : error));
      });
    });
    this.diagnosticsPending = request;
    request.then(() => { this.diagnosticsPending = undefined; }, () => { this.diagnosticsPending = undefined; });
    return request;
  }

  private tracks: PlayerTrack[] = [];
  // ETS 侧对外暴露的音轨/字幕 id -> 真实 mpv track-list id 的映射，仅覆盖由原生
  // track-list 事件枚举出的内嵌轨道（见 mergeNativeTracks）；外挂音频/字幕沿用
  // 原有的本地 id 分配方式直接转发给原生层。
  private readonly nativeTrackIdMap: Map<number, number> = new Map();
  private resumeState?: 'playing' | 'paused';
  // 串行队列执行前先撤销上一次加载的播完资格，覆盖已投递到 JS 的 EOF。
  private mediaRequest: number = 0;
  private loadedRequest: number = -1;
  // 仅撤销真正失败的已提交媒体，不能撤销在串行队列中等待的新 load 请求。
  private failedMediaRequest: number = -2;
  private pendingFileEnd?: NativeBridgeEvent;
  private firstFrameDelivered: boolean = false;
  private leaseEpoch: number = 0;
  // 上一次公开 emit 'position' 事件的时间戳（Date.now() 毫秒）。mpv time-pos 默认每帧
  // 上报，这里保证两次公开 position emit 间隔 ≥ 100ms（与 VidAll_TV IjkPlayerAdapter
  // 100ms 轮询节奏对齐），避免事件洪泛冲垮订阅方。0 表示尚未 emit 过。
  private lastPositionEmitAtMs: number = 0;

  constructor(options?: PlayerOptions, nativeBridge?: NativePlayerBridge) {
    this.compatible = options?.playbackMode === 'compatible';
    this.runtimeGeneration = nativeBridge === undefined ? capturePlayerRuntimeGeneration(this.compatible) : 1;
    this.nativeBridge = nativeBridge ?? createNativePlayerBridge(
      options?.subtitleFontsDir, options?.hardwareDecoding,
      options?.hdrToneMapping, options?.hdrComputePeak, options?.playbackMode, this.runtimeGeneration, options?.perfObservation === true, options?.hdrPeakTiming ?? 'same-frame');
    this.nativeBridge.subscribe((event) => this.handleNativeBridgeEvent(event));
    if (options?.eventListener !== undefined) {
      this.stateMachine.subscribe(options.eventListener);
    }
    this.unsubscribeTerminal = onPlayerTerminal(() => {
      if (playerTerminalError(this.runtimeGeneration, this.compatible) === undefined) return;
      if (this.stateMachine.getReleasePhase() === 'closed') return;
      this.terminal = true; this.diagnosticsRevision++; this.queue.close(new Error('PLAYER_TERMINAL')); this.stateMachine.enterTerminal();
    });
  }

  attachSurface(surface: PlayerSurface): Promise<void> {
    this.diagnosticsRevision++;
    return this.enqueue('attachSurface', () => {
      this.validateSurface(surface);
      if (this.surface !== undefined && this.surface.generation === surface.generation &&
        this.surface.width === surface.width && this.surface.height === surface.height) {
        return;
      }
      if (this.surface !== undefined && surface.generation < this.surface.generation) {
        return;
      }
      return this.nativeBridge.attachSurface(surface).then(() => {
        if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
        this.surface = surface;
        this.stateMachine.setSurfaceGeneration(surface.generation);
        this.deliverPendingFileEnd();
      });
    });
  }

  resizeSurface(surface: PlayerSurface): Promise<void> {
    this.diagnosticsRevision++;
    return this.enqueue('resizeSurface', () => {
      this.validateSurface(surface);
      if (this.surface === undefined || surface.generation !== this.surface.generation) {
        throw lifecycleFailure('INVALID_SURFACE_GENERATION', 'Surface generation is not attached.');
      }
      return this.nativeBridge.resizeSurface(surface).then(() => {
        if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
        this.surface = surface;
        this.stateMachine.setSurfaceGeneration(surface.generation);
      });
    });
  }

  detachSurface(generation: number): Promise<void> {
    this.diagnosticsRevision++;
    return this.enqueue('detachSurface', () => {
      if (this.surface !== undefined && this.surface.generation === generation) {
        return this.nativeBridge.detachSurface(generation).then(() => {
          if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
          this.surface = undefined;
          this.stateMachine.setSurfaceGeneration(undefined);
        });
      }
      return Promise.resolve();
    });
  }

  load(source: MediaSource, onIdentity?: (identity: PlayerLoadIdentity) => void): Promise<void> {
    this.diagnosticsRevision++;
    this.pendingFileEnd = undefined;
    const request = ++this.mediaRequest;
    return this.enqueue('load', () => {
      try {
        validateMediaSource(source);
      } catch (error) {
        const failure: PlayerFailure = error instanceof PlayerFailure ? error : new PlayerFailure({
          domain: 'input',
          code: 'INVALID_MEDIA_SOURCE',
          message: 'Media source validation failed.',
          retryable: false,
          context: {}
        });
        this.stateMachine.transition('error');
        this.stateMachine.emit({ type: 'error', sequence: 0, error: redactError(failure.playerError) });
        throw failure;
      }
      // 串行切源：先终止旧媒体、释放旧 SMB 代理租约并清空轨道与恢复记录，
      // 避免旧连接、旧租约或旧轨道泄漏到新媒体会话。
      this.abortActiveMedia('source-switch');
      const loadGeneration = this.stateMachine.advanceEventEpoch();
      this.loadedRequest = request;
      this.firstFrameDelivered = false;
      // 重置 position 节流窗口，让新媒体的第一个 position 事件能立即下发，而不是
      // 被上一媒体最后一次 emit 的 100ms 窗口卡住。
      this.lastPositionEmitAtMs = 0;
      const trusted = source.webDavHttpsTrust !== undefined || source.webDavHttpsPolicy !== undefined;
      // 声明的外挂 URI/元数据在命令发起时快照，避免等待加载时被调用者修改。
      const audio = source.externalAudio?.map((item: ExternalAudio): ExternalAudio => ({uri: item.uri, title: item.title, language: item.language}));
      const subtitles = source.externalSubtitles?.map((item: ExternalSubtitle): ExternalSubtitle => ({uri: item.uri, title: item.title, format: item.format}));
      return this.nativeBridge.load(source, loadGeneration, onIdentity).then(() => {
        if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
        if (request === this.failedMediaRequest) {
          throw lifecycleFailure('LOAD_IDENTITY_REJECTED', '媒体请求已失效。');
        }
        this.source = source;
        this.sourceWebDavTrusted = trusted;
        this.tracks = [];
      this.recovery.clear();
      if (source.kind === 'localhostProxy' && source.proxyLeaseId !== undefined) {
        this.leaseEpoch++;
        const lease = this.leases.track(source.proxyLeaseId, source.uri, this.leaseEpoch);
        if (lease !== undefined) {
          this.emitLease(lease);
        }
      }
      // HLS/DASH 自适应流分派：原生桥接层需按类型设置 mpv 缓存与 demuxer 选项。
      if (source.kind === 'hls' || source.kind === 'dash') {
        this.emitStreamingConfig(source.kind);
      }
      if (this.tracks.length > 0) {
        this.emitTracks();
      }
      // 切回普通媒体时旧 WebDAV 保护可能仍有效，等待对应新媒体实际确认后再提交；只发布原生已接受的轨道。
      let pushes = Promise.resolve();
      if (audio !== undefined) {
        for (let index = 0; index < audio.length; index++) {
          const item = audio[index];
          pushes = pushes.then(() => this.submitExternalTrack('audio', item.uri, request)).then(() => {
            this.requireCurrentMediaRequest(request);
            this.tracks.push({ id: this.nextTrackId(), kind: 'audio', title: item.title, language: item.language, selected: false, recognitionStatus: 'recognized' });
            this.emitTracks();
          });
        }
      }
      if (subtitles !== undefined) {
        for (let index = 0; index < subtitles.length; index++) {
          const item = subtitles[index];
          pushes = pushes.then(() => this.submitExternalTrack('subtitle', item.uri, request)).then(() => {
            this.requireCurrentMediaRequest(request);
            this.tracks.push({ id: this.nextTrackId(), kind: 'subtitle', title: item.title, selected: false,
              recognitionStatus: item.format === 'pgs' || item.format === 'vobsub' ? 'recognized' : 'renderable' });
            this.emitTracks();
          });
        }
      }
      return pushes;
      });
    });
  }

  play(): Promise<void> {
    return this.enqueue('play', () => {
      const state = this.stateMachine.getState();
      if (state !== 'preparing' && state !== 'paused' && state !== 'buffering') {
        throw lifecycleFailure('INVALID_STATE', 'Play requires prepared, paused, or buffering media.');
      }
      return this.nativeBridge.play();
    });
  }

  pause(): Promise<void> {
    return this.enqueue('pause', () => {
      if (this.stateMachine.getState() !== 'playing' && this.stateMachine.getState() !== 'buffering') {
        throw lifecycleFailure('INVALID_STATE', 'Pause requires playing or buffering media.');
      }
      return this.nativeBridge.pause();
    });
  }

  seekRelative(seconds: number): Promise<void> {
    return this.enqueue('seekRelative', () => {
      this.requireActiveMedia('seekRelative', seconds);
      return this.nativeBridge.seekRelative(seconds);
    });
  }

  seekPercent(percent: number): Promise<void> {
    return this.enqueue('seekPercent', () => {
      if (!Number.isFinite(percent) || percent < 0 || percent > 100) {
        throw lifecycleFailure('INVALID_SEEK_PERCENT', '跳转百分比必须是 0 到 100 之间的有限值。Seek percent must be a finite value between 0 and 100.');
      }
      this.requireActiveMedia('seekPercent', percent);
      return this.nativeBridge.seekPercent(percent);
    });
  }

  setRate(rate: number): Promise<void> {
    return this.enqueue('setRate', () => {
      if (!Number.isFinite(rate) || rate <= 0) {
        throw lifecycleFailure('INVALID_RATE', '播放速度必须是大于零的有限值。Playback rate must be a finite value greater than zero.');
      }
      this.requireActiveMedia('setRate', rate);
      return this.nativeBridge.setRate(rate);
    });
  }

  setPropertyString(property: string, value: string): Promise<void> {
    return this.enqueue('setPropertyString', () => {
      if (property.length === 0) {
        throw lifecycleFailure('INPUT_INVALID', '属性名不能为空。Property name must not be empty.');
      }
      this.requireActiveSessionState('setPropertyString');
      return this.nativeBridge.setPropertyString(property, value);
    });
  }

  setAudioFilter(filter: string): Promise<void> {
    return this.enqueue('setAudioFilter', () => {
      this.requireActiveSessionState('setAudioFilter');
      return this.nativeBridge.setAudioFilter(filter);
    });
  }

  setVolume(volume: number): Promise<void> {
    return this.enqueue('setVolume', () => {
      if (!Number.isFinite(volume) || volume < 0 || volume > 100) {
        throw lifecycleFailure('INVALID_VOLUME', '音量必须是 0 到 100 之间的有限值。Volume must be a finite value between 0 and 100.');
      }
      this.requireActiveSessionState('setVolume');
      return this.nativeBridge.setVolume(volume);
    });
  }

  mute(_muted: boolean): Promise<void> {
    return this.enqueue('mute', () => {});
  }

  selectTrack(kind: PlayerTrackKind, id: number | null): Promise<void> {
    return this.enqueue('selectTrack', () => {
      this.requireActiveMedia('selectTrack', id === null ? 0 : id);
      if (id !== null && (!Number.isFinite(id) || !Number.isInteger(id) || id < 0)) {
        throw lifecycleFailure('INVALID_TRACK_ID', '音轨 ID 必须是非负整数。Track id must be a non-negative integer.');
      }
      const candidates = this.tracks.filter((track: PlayerTrack) => track.kind === kind);
      if (id !== null && candidates.every((track: PlayerTrack) => track.id !== id)) {
        throw lifecycleFailure('TRACK_NOT_FOUND', '指定的音轨或字幕轨道不存在。The requested track does not exist.');
      }
      for (let index = 0; index < candidates.length; index++) {
        candidates[index].selected = id !== null && candidates[index].id === id;
      }
      this.emitTracks();
      // kind === 'subtitle' 且 id === null 表示关闭字幕；映射表命中时说明该 id
      // 来自原生 track-list 枚举，须转发真实 mpv track id，否则按本地 id 直传
      // （外挂音频/字幕在 addExternalAudio/addExternalSubtitle 添加时通常已被
      // mpv 自动选中，这里的直传主要用于后续切换）。
      const nativeTrackId = id === null ? -1 : (this.nativeTrackIdMap.get(id) ?? id);
      const nativeKind: 'audio' | 'subtitle' = kind === 'subtitle' ? 'subtitle' : 'audio';
      return this.nativeBridge.selectTrack(nativeKind, nativeTrackId);
    });
  }

  addExternalAudio(audio: ExternalAudio): Promise<void> {
    return this.enqueue('addExternalAudio', () => {
      this.requireActiveSessionState('addExternalAudio');
      if (this.sourceWebDavTrusted) {
        throw lifecycleFailure('WEBDAV_TLS_SOURCE_RESTRICTED', '受信任 WebDAV HTTPS 会话不允许外挂媒体。');
      }
      validateExternalAudio(audio);
      const uri = audio.uri;
      const track: PlayerTrack = { id: this.nextTrackId(), kind: 'audio', title: audio.title, language: audio.language, selected: false, recognitionStatus: 'recognized' };
      const request = this.loadedRequest;
      return this.submitExternalTrack('audio', uri, request, true).then(() => {
        this.requireCurrentMediaRequest(request);
        this.requireActiveSessionState('addExternalAudio');
        this.tracks.push(track);
        this.emitTracks();
      });
    });
  }

  addExternalSubtitle(subtitle: ExternalSubtitle): Promise<void> {
    return this.enqueue('addExternalSubtitle', () => {
      // 网络失败或停止后进入 error/idle 状态：source 可能仍存在，但会话已不可
      // 继续编辑轨道，需与 selectTrack/setSubtitleDelay 一致地要求活跃状态。
      this.requireActiveSessionState('addExternalSubtitle');
      if (this.sourceWebDavTrusted) {
        throw lifecycleFailure('WEBDAV_TLS_SOURCE_RESTRICTED', '受信任 WebDAV HTTPS 会话不允许外挂媒体。');
      }
      validateExternalSubtitle(subtitle);
      const uri = subtitle.uri;
      const track: PlayerTrack = {
        id: this.nextTrackId(), kind: 'subtitle', title: subtitle.title, selected: false,
        recognitionStatus: subtitle.format === 'pgs' || subtitle.format === 'vobsub' ? 'recognized' : 'renderable'
      };
      const request = this.loadedRequest;
      return this.submitExternalTrack('subtitle', uri, request, true).then(() => {
        this.requireCurrentMediaRequest(request);
        this.requireActiveSessionState('addExternalSubtitle');
        this.tracks.push(track);
        this.emitTracks();
      });
    });
  }

  private requireCurrentMediaRequest(request: number): void {
    if (request === this.failedMediaRequest || request !== this.mediaRequest || request !== this.loadedRequest ||
      this.stateMachine.getReleasePhase() !== 'open') {
      throw lifecycleFailure('LOAD_IDENTITY_REJECTED', '媒体请求已失效。');
    }
  }

  // 只对原生明确报告「新普通媒体尚待确认」的状态重试，且每次绑定当前请求；
  // 新 load/stop/release 推进 mediaRequest，网络失败撤销对应已提交请求，等待立即失效，不阻塞原生执行器。
  private async submitExternalTrack(kind: 'audio' | 'subtitle', uri: string, request: number, requireActive: boolean = false): Promise<void> {
    const deadline = Date.now() + 10000;
    let retries = 0;
    while (true) {
      this.requireCurrentMediaRequest(request);
      if (requireActive) this.requireActiveSessionState('submitExternalTrack');
      try {
        if (kind === 'audio') await this.nativeBridge.addExternalAudio(uri);
        else await this.nativeBridge.addExternalSubtitle(uri);
      } catch (error) {
        if (!(error instanceof PlayerFailure) || error.playerError.code !== 'WEBDAV_TLS_SOURCE_PENDING' || ++retries >= 200 || Date.now() >= deadline) throw error as Error;
        await new Promise<void>((resolve) => { setTimeout(resolve, 50); });
        continue;
      }
      this.requireCurrentMediaRequest(request);
      if (requireActive) this.requireActiveSessionState('submitExternalTrack');
      return;
    }
  }

  setSubtitleDelay(delayMs: number): Promise<void> {
    return this.enqueue('setSubtitleDelay', () => this.requireActiveMedia('setSubtitleDelay', delayMs));
  }

  requestCache(_uri: string): Promise<void> {
    return this.enqueue('requestCache', () => {
      throw lifecycleFailure('FEATURE_UNSUPPORTED', '缓存请求在首期版本不支持 (Cache requests are not supported in the first release).');
    });
  }

  subscribe(listener: (event: PlayerEvent) => void): () => void {
    return this.stateMachine.subscribe(listener);
  }

  reportNativeEvent(event: PlayerEvent): boolean {
    if (this.terminal || this.eventDeliveryFailure !== undefined || playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) return false;
    return this.stateMachine.emitIncoming(event);
  }

  private deliverPendingFileEnd(): void {
    const event = this.pendingFileEnd;
    if (event === undefined || this.surface === undefined) return;
    this.pendingFileEnd = undefined;
    if (this.loadedRequest === this.failedMediaRequest || this.loadedRequest !== this.mediaRequest || this.stateMachine.getReleasePhase() !== 'open') return;
    const state = this.stateMachine.getState();
    if (state !== 'preparing' && state !== 'playing' && state !== 'paused' && state !== 'buffering') return;
    if (event.message === 'completed') {
      this.stateMachine.transition('completed');
    } else {
      this.failedMediaRequest = this.loadedRequest;
      this.stateMachine.transition('error');
      this.stateMachine.emit({ type: 'error', sequence: 0, error: redactError({
        domain: 'native', code: 'NATIVE_PLAYBACK_FAILED', message: 'libmpv playback failed', retryable: false, context: {}
      }) });
    }
  }

  private handleNativeBridgeEvent(event: NativeBridgeEvent): void {
    if (this.terminal || playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) return;
    if (event.type === 'error' && event.message === 'PLAYER_EVENT_QUEUE_FULL') {
      // 交付队列属于整个桥会话；切源/换 Surface 后仍必须看到它的失败。
      this.failEventDelivery();
      return;
    }
    if (this.eventDeliveryFailure !== undefined) return;
    if (event.type === 'fileEnd') {
      if (this.loadedRequest !== this.failedMediaRequest && this.loadedRequest === this.mediaRequest && this.stateMachine.getReleasePhase() === 'open' &&
        this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence)) {
        this.pendingFileEnd = event;
        this.deliverPendingFileEnd();
      }
      return;
    }
    if (event.type === 'state' && event.message === 'preparing') {
      if (this.loadedRequest !== this.failedMediaRequest && this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        this.stateMachine.transition('preparing');
      }
      return;
    }
    if (event.type === 'state' && event.message === 'playing') {
      const state = this.stateMachine.getState();
      if (this.loadedRequest !== this.mediaRequest || this.firstFrameDelivered ||
        state === 'idle' || state === 'error' || state === 'released' ||
        !this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration) ||
        !this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence)) return;
      this.firstFrameDelivered = true;
      // 极短媒体可在首帧消息送达前播完。交付真实首帧，同时保留已完成状态。
      if (state !== 'completed') this.stateMachine.transition('playing');
      this.stateMachine.emit({ type: 'firstFrame', sequence: event.sequence, surfaceGeneration: event.surfaceGeneration });
      return;
    }
    if (event.type === 'state' && event.message === 'completed') {
      // 仅原生同一媒体entry的正常EOF可进入既有completed状态；释放/旧上下文先拒绝。
      const state = this.stateMachine.getState();
      if (this.loadedRequest === this.mediaRequest &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration) &&
        (state === 'preparing' || state === 'playing' || state === 'paused' || state === 'buffering') &&
        this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence)) {
        this.stateMachine.transition('completed');
      }
      return;
    }
    if (event.type === 'state' && event.message === 'paused') {
      // native 侧 mpv "pause" 属性变为 true（如调用 pause() 或用户在其他入口暂停），
      // 转译为公开的 paused 状态，使 play()/pause() 的状态机校验能正确匹配。
      if (this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        const state = this.stateMachine.getState();
        if (state === 'playing' || state === 'buffering') {
          this.stateMachine.transition('paused');
        }
      }
      return;
    }
    if (event.type === 'state' && event.message === 'resumed') {
      // native 侧 mpv "pause" 属性变回 false（暂停后恢复播放），转译为 playing 状态。
      // 与首帧 'playing' 分开处理，避免重复触发 firstFrame 事件。
      if (this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        const state = this.stateMachine.getState();
        if (state === 'paused' || state === 'buffering') {
          this.stateMachine.transition('playing');
        }
      }
      return;
    }
    if (event.type === 'tracks') {
      // message 编码为原生 track-list 快照（见 napi_init.cpp 的 EncodeTrackList），
      // 上报媒体内嵌的音轨/字幕元数据；此前该属性从未被观察，导致这些轨道对
      // ArkTS 层完全不可见，音轨/字幕选择功能形同虚设。
      if (this.loadedRequest !== this.failedMediaRequest && this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        this.mergeNativeTracks(event.message);
      }
      return;
    }
    if (event.type === 'videoParams') {
      // message 编码格式（渐进扩展）：
      // 旧格式："宽x高" 或 "宽x高|hwdec值"
      // 新格式："宽x高|hwdec|pixfmt|bitDepth|primaries|transfer|matrix|videoRange|fps|rotation|aspectRatio|interlaced|colorLevels|bitrate|renderBackend"
      // hwdec-current 仅解码器选择信息，不是实际硬件输出证明。
      // hw1 后缀必须匹配当前 load/Surface，旧协议或未知保持 unknown。
      // issue #77：原生层已在末尾追加 renderBackend（vulkan/opengles/software/unavailable，
      // 供 App 端做 DV 渲染能力提示）。SDK 公开的 VideoParams 已暴露该字段（索引 14），
      // 消费方可直接从 params.renderBackend 读取，无需再解析原始 message。
      if (this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        const pipeParts = event.message.split('|');
        const dimParts = pipeParts[0].split('x');
        if (dimParts.length === 2) {
          const width = Number(dimParts[0]);
          const height = Number(dimParts[1]);
          if (Number.isFinite(width) && Number.isFinite(height) && width > 0 && height > 0) {
            const params: VideoParams = { width, height };
            const hw = parseHardwareOutputObservation(pipeParts, event.eventEpoch, event.surfaceGeneration);
            if (hw !== undefined) params.hardwareDecoding = hw;
            // 扩展色彩与格式元数据（索引2-11）
            if (pipeParts.length > 2 && pipeParts[2].length > 0) {
              params.pixelFormat = pipeParts[2];
            }
            if (pipeParts.length > 3 && pipeParts[3].length > 0) {
              const bd = Number(pipeParts[3]);
              if (Number.isFinite(bd) && bd > 0) {
                params.bitDepth = bd;
              }
            }
            if (pipeParts.length > 4 && pipeParts[4].length > 0) {
              params.colorPrimaries = pipeParts[4];
            }
            if (pipeParts.length > 5 && pipeParts[5].length > 0) {
              params.colorTransfer = pipeParts[5];
            }
            if (pipeParts.length > 6 && pipeParts[6].length > 0) {
              params.colorMatrix = pipeParts[6];
            }
            if (pipeParts.length > 7 && pipeParts[7].length > 0) {
              params.videoRange = pipeParts[7];
            }
            if (pipeParts.length > 8 && pipeParts[8].length > 0) {
              const fps = Number(pipeParts[8]);
              if (Number.isFinite(fps) && fps > 0) {
                params.fps = fps;
              }
            }
            if (pipeParts.length > 9 && pipeParts[9].length > 0) {
              const rot = Number(pipeParts[9]);
              if (Number.isFinite(rot) && rot !== 0) {
                params.rotation = rot;
              }
            }
            if (pipeParts.length > 10 && pipeParts[10].length > 0) {
              params.aspectRatio = pipeParts[10];
            }
            if (pipeParts.length > 11 && pipeParts[11].length > 0) {
              params.isInterlaced = pipeParts[11] === '1';
            }
            if (pipeParts.length > 12 && pipeParts[12].length > 0) {
              params.colorLevels = pipeParts[12];
            }
            if (pipeParts.length > 13 && pipeParts[13].length > 0) {
              const vb = Number(pipeParts[13]);
              if (Number.isFinite(vb) && vb > 0) {
                params.videoBitrate = vb;
              }
            }
            // 渲染后端（索引14，issue #77）：反映实际渲染路径。仅接受契约允许的取值。
            if (pipeParts.length > 14 && pipeParts[14].length > 0) {
              const backend = pipeParts[14];
              if (backend === 'vulkan' || backend === 'opengles' || backend === 'software' || backend === 'unavailable') {
                params.renderBackend = backend;
              }
            }
            // v1 DV 快照仅在生产端提供明确协议并通过同一 eventEpoch / Surface fence 时附加。
            const dv = parseDolbyVisionObservation(stripHardwareOutputSuffix(pipeParts), params.renderBackend);
            if (dv !== undefined) params.dolbyVision = dv;
            this.stateMachine.emit({ type: 'videoParams', sequence: event.sequence,
              surfaceGeneration: event.surfaceGeneration, params });
          }
        }
      }
      return;
    }
    if (event.type === 'audioParams') {
      // message 编码格式："samplerate|channels|channelCount|format|audioBitrate"
      // channels 为声道布局字符串（如 "stereo"/"5.1"），channelCount 为声道数。
      if (this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        const pipeParts = event.message.split('|');
        const params: AudioParams = {};
        if (pipeParts.length > 0 && pipeParts[0].length > 0) {
          const sr = Number(pipeParts[0]);
          if (Number.isFinite(sr) && sr > 0) {
            params.sampleRate = sr;
          }
        }
        if (pipeParts.length > 1 && pipeParts[1].length > 0) {
          params.channelLayout = pipeParts[1];
        }
        if (pipeParts.length > 2 && pipeParts[2].length > 0) {
          const cc = Number(pipeParts[2]);
          if (Number.isFinite(cc) && cc > 0) {
            params.channels = cc;
          }
        }
        if (pipeParts.length > 3 && pipeParts[3].length > 0) {
          params.sampleFormat = pipeParts[3];
        }
        if (pipeParts.length > 4 && pipeParts[4].length > 0) {
          const ab = Number(pipeParts[4]);
          if (Number.isFinite(ab) && ab > 0) {
            params.audioBitrate = ab;
          }
        }
        this.stateMachine.emit({ type: 'audioParams', sequence: event.sequence, params });
      }
      return;
    }
    if (event.type === 'position') {
      // message 为 JSON 字符串 {"positionMs":<number>,"durationMs":<number>}，来自
      // mpv "time-pos"/"duration" 属性（C++ 侧已 ×1000 转毫秒）。VidAll_TV 的 IPlayer
      // 契约要求 onTimeUpdate(currentTime) 回调以驱动进度条与续播，之前该通路完全缺失。
      // 节流：同一 100ms 窗口内的连续事件只放行一个，避免 mpv 高频上报冲垮订阅方。
      if (event.message.length === 0) {
        return;
      }
      let parsed: Record<string, Object>;
      try {
        parsed = JSON.parse(event.message) as Record<string, Object>;
      } catch (_) {
        return;
      }
      const positionMs = Number(parsed['positionMs']);
      const durationMs = Number(parsed['durationMs']);
      if (!Number.isFinite(positionMs) || !Number.isFinite(durationMs)) {
        return;
      }
      if (this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        const now = Date.now();
        if (now - this.lastPositionEmitAtMs >= 100) {
          this.lastPositionEmitAtMs = now;
          this.stateMachine.emit({ type: 'position', sequence: event.sequence, positionMs, durationMs });
        }
      }
      return;
    }
    if (event.type === 'subtitleText') {
      // message 为 mpv "sub-text" 属性上报的当前字幕纯文本（空字符串表示当前无
      // 字幕命中）。独立于软件渲染合成管线是否把字幕像素画进视频帧，供消费方
      // （entry 调试页、vidall-tv 等）自行绘制字幕 UI、验证字幕解析是否生效。
      if (this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
        this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
        this.stateMachine.emit({ type: 'subtitleText', sequence: event.sequence, subtitleText: event.message });
      }
      return;
    }
    if (event.type === 'error' && this.loadedRequest !== this.failedMediaRequest &&
      this.stateMachine.acceptNativeSequence(event.eventEpoch, event.sequence) &&
      this.stateMachine.matchesNativeContext(event.eventEpoch, event.surfaceGeneration)) {
      this.failedMediaRequest = this.loadedRequest;
      this.pendingFileEnd = undefined;
      this.stateMachine.transition('error');
      this.stateMachine.emit({ type: 'error', sequence: 0, error: redactError({
        domain: 'native', code: 'NATIVE_PLAYBACK_FAILED', message: event.message,
        retryable: false, context: {}
      }) });
    }
  }

  stop(): Promise<void> {
    this.diagnosticsRevision++;
    this.mediaRequest++;
    this.pendingFileEnd = undefined;
    return this.enqueue('stop', () => {
      const state = this.stateMachine.getState();
      if (state === 'completed') {
        this.abortActiveMedia('stop');
        this.source = undefined;
        return;
      }
      if (state === 'idle' || state === 'error') {
        return;
      }
      if (state !== 'preparing' && state !== 'playing' && state !== 'paused' && state !== 'buffering') {
        throw lifecycleFailure('INVALID_STATE', 'Stop requires an active media session.');
      }
      return this.nativeBridge.stop().then(() => {
        if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
        this.abortActiveMedia('stop');
        this.source = undefined;
      });
    });
  }

  release(): Promise<void> {
    const fatal = playerTerminalError(this.runtimeGeneration, this.compatible);
    if (fatal !== undefined) return Promise.reject(fatal);
    this.diagnosticsRevision++;
    this.diagnosticsClosed = true;
    this.mediaRequest++;
    this.pendingFileEnd = undefined;
    if (this.stateMachine.getReleasePhase() !== 'open') {
      return Promise.resolve();
    }
    this.queue.close();
    return this.nativeBridge.release().then(() => {
      if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
      // Native release completes before the public session publishes closed.
      this.releaseLeases('release');
      this.stateMachine.release();
      this.surface = undefined;
      this.stateMachine.setSurfaceGeneration(undefined);
      this.source = undefined;
      this.tracks = [];
      this.lastPositionEmitAtMs = 0;
    }).finally(() => {
      // 释放拒绝仍原样上抛；只取消 JS 生命周期订阅，不触碰原生隔离资源。
      this.unsubscribeTerminal?.();
      this.unsubscribeTerminal = undefined;
    });
  }

  getFrameData(): FrameData | null {
    if (this.eventDeliveryFailure !== undefined) return null;
    if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) return null;
    return this.nativeBridge.getFrameData();
  }

  // 供原生适配层上报 paused-for-cache / cache-buffering-state：
  // paused=true 进入 buffering 并记住恢复目标，paused=false 恢复原状态。
  reportBuffering(paused: boolean, percent?: number): void {
    if (this.stateMachine.getReleasePhase() !== 'open') {
      return;
    }
    const state = this.stateMachine.getState();
    if (paused) {
      if (state === 'playing' || state === 'paused') {
        this.resumeState = state;
        this.stateMachine.transition('buffering');
        this.emitBuffering(true, percent);
      } else if (state === 'buffering') {
        this.emitBuffering(true, percent);
      }
      return;
    }
    if (state === 'buffering') {
      const resume = this.resumeState === 'paused' ? 'paused' : 'playing';
      this.resumeState = undefined;
      this.stateMachine.transition(resume);
      this.emitBuffering(false, percent);
    }
  }

  // 供原生适配层上报网络失败：清理旧连接/旧媒体状态后进入 error，
  // 事件的 retryable 与稳定码决定消费者重试还是展示不可恢复原因。
  reportNetworkFailure(failure: PlayerFailure): void {
    if (this.stateMachine.getReleasePhase() !== 'open') {
      return;
    }
    const state = this.stateMachine.getState();
    if (state === 'idle' || state === 'released' || state === 'error') {
      return;
    }
    // 同步撤销正在等待的原生外挂/加载结果及旧 EOF，先于轨道清空和错误事件。
    this.failedMediaRequest = this.loadedRequest;
    this.pendingFileEnd = undefined;
    this.recovery.recordFailure(failure);
    if (this.tracks.length > 0) {
      this.tracks = [];
      this.emitTracks();
    }
    this.releaseLeases('network-failure');
    this.resumeState = undefined;
    this.stateMachine.transition('error');
    this.stateMachine.emit({ type: 'error', sequence: 0, error: redactError(failure.playerError) });
  }

  networkRecovery(): NetworkRecoveryController {
    return this.recovery;
  }

  private failEventDelivery(): void {
    if (this.eventDeliveryFailure !== undefined || this.stateMachine.getReleasePhase() !== 'open') return;
    const failure = new PlayerFailure({ domain: 'native', code: 'PLAYER_EVENT_QUEUE_FULL',
      message: '播放器事件处理失败，请释放会话后重新打开视频。', retryable: false, context: {} });
    this.eventDeliveryFailure = failure;
    this.diagnosticsRevision++;
    this.mediaRequest++;
    this.pendingFileEnd = undefined;
    this.queue.close(failure);
    if (this.stateMachine.getState() === 'completed') this.stateMachine.transition('idle');
    this.stateMachine.transition('error');
    this.stateMachine.emit({ type: 'error', sequence: 0, error: failure.playerError });
  }

  private enqueue(_name: string, operation: () => void | Promise<void>): Promise<void> {
    const fatal = playerTerminalError(this.runtimeGeneration, this.compatible);
    if (fatal !== undefined) return Promise.reject(fatal);
    return this.queue.enqueue(() => {
      const error = playerTerminalError(this.runtimeGeneration, this.compatible);
      if (error !== undefined) return Promise.reject(error);
      return Promise.resolve(operation()).then(() => {
        if (this.eventDeliveryFailure !== undefined) throw this.eventDeliveryFailure;
        if (playerTerminalError(this.runtimeGeneration, this.compatible) !== undefined) throw new Error('PLAYER_TERMINAL');
      });
    }).catch((error: Error) => {
      if (error instanceof PlayerFailure && error.playerError.code === 'PLAYER_EVENT_QUEUE_FULL') this.failEventDelivery();
      throw error;
    });
  }

  private abortActiveMedia(reason: string): void {
    this.releaseLeases(reason);
    if (this.tracks.length > 0) {
      this.tracks = [];
      this.emitTracks();
    }
    this.resumeState = undefined;
    const state = this.stateMachine.getState();
    if (state === 'playing' || state === 'paused' || state === 'buffering' || state === 'preparing') {
      this.stateMachine.transition('idle');
    }
  }

  private releaseLeases(reason: string): void {
    const requested = this.leases.requestReleaseAll(reason);
    for (let index = 0; index < requested.length; index++) {
      this.emitLease(requested[index]);
      this.emitLeaseReleaseRequestedLog(requested[index]);
    }
  }

  private emitLease(record: ProxyLeaseRecord): void {
    this.stateMachine.emit({
      type: 'proxyLease',
      sequence: 0,
      lease: {
        leaseId: record.leaseId,
        state: record.state,
        epoch: record.epoch,
        retryable: record.retryable
      }
    });
  }

  private emitLeaseReleaseRequestedLog(record: ProxyLeaseRecord): void {
    const message = `Proxy lease ${record.leaseId} release requested.`;
    this.stateMachine.emit({
      type: 'log',
      sequence: 0,
      message: message,
      log: { level: 'info', module: 'player-session', message: message }
    });
  }

  private emitBuffering(paused: boolean, percent?: number): void {
    const event: PlayerEvent = { type: 'buffering', sequence: 0, paused: paused };
    if (percent !== undefined && Number.isFinite(percent)) {
      event.percent = percent;
    }
    this.stateMachine.emit(event);
  }

  private nextTrackId(): number {
    let highestId = 0;
    for (let index = 0; index < this.tracks.length; index++) {
      if (this.tracks[index].id < PlayerSession.NATIVE_TRACK_ID_OFFSET) highestId = Math.max(highestId, this.tracks[index].id);
    }
    return highestId + 1;
  }

  // 原生 track-list 枚举出的内嵌轨道 id 起点，避免与外挂音频/字幕的本地 id
  // （从 1 开始递增，见 nextTrackId）互相碰撞。
  private static readonly NATIVE_TRACK_ID_OFFSET: number = 100000;

  private mergeNativeTracks(encoded: string): void {
    const offset = PlayerSession.NATIVE_TRACK_ID_OFFSET;
    // 移除上一次的内嵌轨道快照，保留仅来自本地外挂音频/字幕逻辑的轨道，
    // 避免原生每次 track-list 变化都重复累积同一批内嵌轨道。
    this.tracks = this.tracks.filter((track: PlayerTrack) => track.id < offset);
    this.nativeTrackIdMap.clear();
    if (encoded.length > 0) {
      // 新格式：去重键 \x1f JSON（最后一个 \x1f 分隔）
      // 旧格式：纯 \x1e/\x1f 分隔的5字段编码
      const lastSep = encoded.lastIndexOf('\x1f');
      let jsonPart: string | null = null;
      if (lastSep >= 0) {
        const candidate = encoded.substring(lastSep + 1);
        if (candidate.startsWith('[')) {
          try {
            const parsed: Object[] = JSON.parse(candidate) as Object[];
            if (Array.isArray(parsed)) {
              jsonPart = candidate;
            }
          } catch (_e) {
            // 非有效 JSON，回退旧格式
          }
        }
      }
      if (jsonPart !== null) {
        const parsed: Array<Record<string, Object>> = JSON.parse(jsonPart!) as Array<Record<string, Object>>;
        this.mergeNativeTracksJson(parsed, offset);
      } else {
        this.mergeNativeTracksLegacy(encoded, offset);
      }
    }
    this.emitTracks();
  }

  private mergeNativeTracksJson(records: Array<Record<string, Object>>, offset: number): void {
    for (let index = 0; index < records.length; index++) {
      const r = records[index];
      const nativeId = Number(r['id'] ?? -1);
      const rawType = String(r['type'] ?? '');
      const kind: string = rawType === 'sub' ? 'subtitle' : rawType;
      if (!Number.isFinite(nativeId) || nativeId < 0 || (kind !== 'audio' && kind !== 'subtitle' && kind !== 'video')) {
        continue;
      }
      const etsId = offset + nativeId;
      const selected = r['selected'] === 1 || r['selected'] === true;
      const track: PlayerTrack = {
        id: etsId,
        kind: kind as PlayerTrackKind,
        selected: selected,
        recognitionStatus: 'recognized'
      };
      const lang = String(r['lang'] ?? '');
      if (lang.length > 0) {
        track.language = lang;
      }
      const title = String(r['title'] ?? '');
      if (title.length > 0) {
        track.title = title;
      }
      // FFmpeg stream index is independent of the mpv selection id; 0 is valid.
      const streamIndex = r['ff_index'] ?? r['ff-index'];
      if (typeof streamIndex === 'number' && Number.isSafeInteger(streamIndex) && streamIndex >= 0) {
        track.streamIndex = streamIndex;
      }
      // 扩展元数据
      const codec = String(r['codec'] ?? '');
      if (codec.length > 0) {
        track.codec = codec;
      }
      const profile = String(r['profile'] ?? '');
      if (profile.length > 0) {
        track.profile = profile;
      }
      const level = r['level'];
      if (level !== undefined && level !== null && Number.isFinite(Number(level)) && Number(level) > 0) {
        track.level = Number(level);
      }
      const bitrate = r['bitrate'] ?? r['demux-bitrate'];
      if (bitrate !== undefined && bitrate !== null && Number.isFinite(Number(bitrate)) && Number(bitrate) > 0) {
        track.bitrate = Number(bitrate);
      }
      const isDefault = r['default'];
      if (isDefault !== undefined && isDefault !== null) {
        track.isDefault = isDefault === 1 || isDefault === true;
      }
      const isForced = r['forced'];
      if (isForced !== undefined && isForced !== null) {
        track.isForced = isForced === 1 || isForced === true;
      }
      // 音频轨道特有
      if (kind === 'audio') {
        const sampleRate = r['demux_samplerate'] ?? r['demux-samplerate'];
        if (sampleRate !== undefined && sampleRate !== null && Number.isFinite(Number(sampleRate)) && Number(sampleRate) > 0) {
          track.sampleRate = Number(sampleRate);
        }
        const legacyChannels = r['demux-channels'];
        const channels = r['demux_channel_count'] ?? r['demux-channel-count'] ?? r['demux_channels'] ??
          (typeof legacyChannels === 'number' ? legacyChannels : undefined);
        if (typeof channels === 'number' && Number.isSafeInteger(channels) && channels > 0) {
          track.channels = channels;
        }
        const layout = r['demux_channel_layout'] ?? r['demux-channel-layout'] ?? legacyChannels;
        if (typeof layout === 'string' && layout.length > 0) {
          track.channelLayout = layout;
        }
      }
      // 视频轨道特有（如果 type 包含 video）
      if (kind === 'video') {
        const fps = r['demux_fps'] ?? r['demux-fps'];
        if (fps !== undefined && fps !== null && Number.isFinite(Number(fps)) && Number(fps) > 0) {
          track.fps = Number(fps);
        }
        const resolution = String(r['resolution'] ?? '');
        if (resolution.length > 0) {
          track.resolution = resolution;
        }
      }
      this.tracks.push(track);
      this.nativeTrackIdMap.set(etsId, nativeId);
    }
  }

  private mergeNativeTracksLegacy(encoded: string, offset: number): void {
    const records = encoded.split('\x1e');
    for (let index = 0; index < records.length; index++) {
      const fields = records[index].split('\x1f');
      if (fields.length !== 5) {
        continue;
      }
      const nativeId = Number(fields[0]);
      const kind = fields[1];
      const language = fields[2];
      const title = fields[3];
      const selected = fields[4] === '1';
      if (!Number.isFinite(nativeId) || nativeId < 0 || (kind !== 'audio' && kind !== 'subtitle')) {
        continue;
      }
      const etsId = offset + nativeId;
      const track: PlayerTrack = {
        id: etsId,
        kind: kind as PlayerTrackKind,
        selected: selected,
        recognitionStatus: 'recognized'
      };
      if (language.length > 0) {
        track.language = language;
      }
      if (title.length > 0) {
        track.title = title;
      }
      this.tracks.push(track);
      this.nativeTrackIdMap.set(etsId, nativeId);
    }
  }

  private emitTracks(): void {
    // 深拷贝轨道快照：监听器可能保留事件对象，后续 selected 等字段
    // 变更不能污染已投递事件中的轨道状态。
    const snapshot: PlayerTrack[] = [];
    for (let index = 0; index < this.tracks.length; index++) {
      const track = this.tracks[index];
      const copy: PlayerTrack = {
        id: track.id,
        kind: track.kind,
        selected: track.selected,
        recognitionStatus: track.recognitionStatus
      };
      if (track.language !== undefined) {
        copy.language = track.language;
      }
      if (track.title !== undefined) {
        copy.title = track.title;
      }
      // 扩展元数据深拷贝，源 streamIndex（包含有效 0）不可替代选轨 id。
      if (track.streamIndex !== undefined) { copy.streamIndex = track.streamIndex; }
      if (track.codec !== undefined) { copy.codec = track.codec; }
      if (track.profile !== undefined) { copy.profile = track.profile; }
      if (track.level !== undefined) { copy.level = track.level; }
      if (track.bitrate !== undefined) { copy.bitrate = track.bitrate; }
      if (track.isDefault !== undefined) { copy.isDefault = track.isDefault; }
      if (track.isForced !== undefined) { copy.isForced = track.isForced; }
      if (track.resolution !== undefined) { copy.resolution = track.resolution; }
      if (track.fps !== undefined) { copy.fps = track.fps; }
      if (track.aspectRatio !== undefined) { copy.aspectRatio = track.aspectRatio; }
      if (track.isInterlaced !== undefined) { copy.isInterlaced = track.isInterlaced; }
      if (track.sampleRate !== undefined) { copy.sampleRate = track.sampleRate; }
      if (track.channels !== undefined) { copy.channels = track.channels; }
      if (track.channelLayout !== undefined) { copy.channelLayout = track.channelLayout; }
      snapshot.push(copy);
    }
    this.stateMachine.emit({ type: 'tracks', sequence: 0, tracks: snapshot });
  }

  private emitStreamingConfig(kind: string): void {
    const isAdaptive = kind === 'hls' || kind === 'dash';
    this.stateMachine.emit({
      type: 'streamingConfig',
      sequence: 0,
      streamingConfig: {
        kind: kind as 'hls' | 'dash',
        networkRecovery: isAdaptive,
        segmentTimelineEnabled: isAdaptive,
      },
    });
  }

  private validateSurface(surface: PlayerSurface): void {
    if (surface.componentId.length === 0 || !Number.isFinite(surface.generation) ||
      !Number.isFinite(surface.width) || !Number.isFinite(surface.height) ||
      !Number.isInteger(surface.generation) || surface.generation < 1 ||
      surface.width <= 0 || surface.height <= 0) {
      throw lifecycleFailure('INVALID_SURFACE', 'Surface 必须包含组件 ID、正整数 generation 和有限的正尺寸。Surface must have a component id, a positive integer generation, and finite positive dimensions.');
    }
  }

  private requireActiveSessionState(command: string): void {
    const state = this.stateMachine.getState();
    if (this.source === undefined || (state !== 'preparing' && state !== 'playing' && state !== 'paused' && state !== 'buffering')) {
      throw lifecycleFailure('INVALID_STATE', `${command} 需要已加载的媒体。${command} requires loaded media.`);
    }
  }

  private requireActiveMedia(command: string, value: number): void {
    if (!Number.isFinite(value)) {
      throw lifecycleFailure('INVALID_CONTROL_VALUE', `${command} 需要有限数值。${command} requires a finite value.`);
    }
    this.requireActiveSessionState(command);
  }
}
