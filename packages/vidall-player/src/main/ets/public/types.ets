export type PlayerState = 'idle' | 'preparing' | 'playing' | 'paused' |
  'buffering' | 'completed' | 'error' | 'released';
export type PlayerTrackKind = 'audio' | 'video' | 'subtitle';
export type PlayerEventType = 'state' | 'firstFrame' | 'position' | 'buffering' | 'tracks' |
  'videoParams' | 'audioParams' | 'proxyLease' | 'streamingConfig' | 'log' | 'closed' | 'error' | 'subtitleText';

export interface PlayerSurface {
  componentId: string;
  generation: number;
  width: number;
  height: number;
}

export interface PlayerOptions {
  // 仅诊断测试显式开启；默认 false，不修改渲染/同步策略或逐帧记录。
  perfObservation?: boolean;
  // 默认同帧；显式 delayed 可滞后一个已处理帧，切场可能闪烁。
  hdrPeakTiming?: 'same-frame' | 'delayed';
  // compatible 同时使用软件解码与软件渲染，优先于 hardwareDecoding。
  // standard 保持现有零拷贝选择；该选项不代表进程终局恢复已获准。
  playbackMode?: 'standard' | 'compatible';
  eventListener?: (event: PlayerEvent) => void;
  // 仅允许通过真实运行时参数报告的高级显示项；裁剪、去隔行和截图固定不支持。
  advancedVideoOptions?: ('rotation' | 'pixelAspectRatio')[];
  // HarmonyOS 沙箱内没有系统 fontconfig，libass 默认的字体查找会失败，导致字幕轨道
  // 被选中但不可见。传入一个真实文件系统目录（应用需预先把字体解包到此目录），
  // 原生层会用它替代 fontconfig 完成字幕字体匹配。省略则不设置任何字体目录。
  subtitleFontsDir?: string;
  // 硬件解码策略。libmpv 编译时已通过 --enable-ohcodec 集成 OHOS 硬件解码后端
  // （链接 libnative_media_vdec.so），由原生层 mpv 的 hwdec 选项驱动。
  // - 'auto'（默认）：优先使用 ohcodec 硬件解码，硬解失败自动回退软件解码；
  // - 'disabled'：强制纯软件解码（兼容性最高，但高分辨率/高码率可能卡顿）。
  // 省略时按 'auto' 处理。硬件解码是否真正生效由 VideoParams.hardwareDecoding 上报。
  hardwareDecoding?: 'auto' | 'disabled';
  // HDR tone mapping 曲线（issue #66）：libmpv 渲染 API 后端（vo_gpu）支持的一组曲线，
  // 决定 HDR10(PQ)/HLG/BT.2020 内容 tone map 到目标显示时的亮度压缩方式。
  // 缺省为 'bt.2390'（ITU-R BT.2390，mpv "auto" 对 HDR 也最终解析到该曲线，显式缺省
  // 保证 HDR 兜底路径不依赖平台 auto 猜测）。可选 'auto'/'mobius'/'reinhard'/'hable'/
  // 'gamma'/'linear'/'clip'。映射到 mpv "tone-mapping" 选项。
  hdrToneMapping?: 'auto' | 'bt.2390' | 'mobius' | 'reinhard' | 'hable' | 'gamma' | 'linear' | 'clip';
  // HDR 峰值亮度检测（issue #66）：是否让 mpv 从视频信号峰值（sig-peak）动态计算
  // tone mapping 的输入峰值。'enabled' → mpv "hdr-compute-peak=yes"；'disabled' → "no"；
  // 缺省为 'auto'（mpv 在支持 compute 时启用，否则优雅降级）。映射到 mpv "hdr-compute-peak" 选项。
  hdrComputePeak?: 'auto' | 'enabled' | 'disabled';
}

export interface PlayerLoadIdentity {
  readonly sessionId: string;
  readonly loadGeneration: string;
}

// 仅允许调用方显式批准的私有 WebDAV 证书。PEM 必须为 app 私有内容寻址文件；
// sha256 是已保存 PEM 原始字节摘要，而不是通过网络自动采集的信任。
export interface WebDavHttpsTrust {
  readonly origin: string;
  readonly certificatePemPath: string;
  readonly certificatePemSha256: string;
  // 用户批准的证书 DER 原字节 SHA-256，实际 TLS peer leaf 必须精确匹配。
  readonly certificateDerSha256: string;
  readonly peerName: string;
}

// 调用方必须已对精确来源明确选择证书验证例外；不是证书信任或身份认证。
export interface WebDavHttpsPolicy {
  readonly mode: 'ignore_certificate';
  readonly origin: string;
}

export interface MediaSource {
  kind: 'localFile' | 'http' | 'https' | 'hls' | 'dash' | 'localhostProxy' | 'smb';
  uri: string;
  headers?: Record<string, string>;
  // 仅直接 RFC1918 IPv4 HTTPS MKV、MP4/MOV、TS 文件，省略时维持普通 TLS 验证。
  webDavHttpsTrust?: WebDavHttpsTrust;
  // 与 webDavHttpsTrust 互斥，仅同一私有 HTTPS 直接媒体来源。
  webDavHttpsPolicy?: WebDavHttpsPolicy;
  externalAudio?: ExternalAudio[];
  externalSubtitles?: ExternalSubtitle[];
  proxyLeaseId?: string;
}

export interface ExternalAudio {
  uri: string;
  title?: string;
  language?: string;
}

export interface ExternalSubtitle {
  uri: string;
  title?: string;
  format?: 'srt' | 'ass' | 'ssa' | 'webvtt' | 'pgs' | 'vobsub';
}

export interface PlayerTrack {
  id: number;
  // FFmpeg 源内 stream index（0 合法）；仅元数据，不能替代 id 选择轨道，未知省略。
  streamIndex?: number;
  kind: PlayerTrackKind;
  language?: string;
  title?: string;
  selected: boolean;
  recognitionStatus: 'recognized' | 'renderable' | 'degraded' | 'unsupported';
  // 扩展轨道元数据（来自 mpv track-list/N/*）
  codec?: string;
  profile?: string;
  level?: number;
  bitrate?: number;
  isDefault?: boolean;
  isForced?: boolean;
  // 视频轨道特有
  resolution?: string;
  fps?: number;
  aspectRatio?: string;
  isInterlaced?: boolean;
  // 音频轨道特有
  sampleRate?: number;
  channels?: number;
  channelLayout?: string;
}

export interface PlayerError {
  domain: 'input' | 'network' | 'security' | 'media' | 'render' | 'native' | 'lifecycle';
  code: string;
  message: string;
  retryable: boolean;
  context: Record<string, string | number | boolean>;
}

// 仅描述当前媒体、当前 Surface 已观察到的 DV 事实；缺失字段表示未知。
export interface DolbyVisionObservation {
  profile?: number;
  baseLayerCompatibilityId?: number;
  rpuApplied?: boolean;
  enhancementLayerPresent?: boolean;
  enhancementLayerType?: 'MEL' | 'FEL';
  enhancementLayerApplied?: boolean;
  // SDR/HDR10/HLG 表示实际输出范围，不是源 transfer 或 sig-peak。原生 DV 输出单独验证。
  outputDynamicRange?: 'SDR' | 'HDR10' | 'HLG' | 'DOLBY_VISION' | 'unknown';
}

export interface VideoParams {
  dolbyVision?: DolbyVisionObservation;
  width: number;
  height: number;
  pixelFormat?: string;
  rotation?: number;
  pixelAspectRatio?: string;
  decoder?: string;
  // active/fallback 仅当前媒体与 Surface 已实际提交硬件/软件帧；未证实则省略。
  // unavailable 表示明确的禁用策略，而非未观察到输出。
  hardwareDecoding?: 'active' | 'fallback' | 'unavailable';
  // 扩展视频参数元数据（来自 mpv video-params/*）
  bitDepth?: number;
  colorPrimaries?: string;
  colorTransfer?: string;
  colorMatrix?: string;
  videoRange?: string;
  fps?: number;
  aspectRatio?: string;
  isInterlaced?: boolean;
  colorLevels?: string;
  videoBitrate?: number; // 实时视频码率（bps，来自 mpv video-bitrate）
  // 渲染后端（issue #77，反映实际渲染路径）：vulkan=vo_gpu_next 可正常 DV reshape；
  // opengles/software=render API 不可 reshape（OpenGles 无法升级 GL 时实际为 software）。
  renderBackend?: 'vulkan' | 'opengles' | 'software' | 'unavailable';
}

export interface AudioParams {
  sampleRate?: number;
  channels?: number;
  channelLayout?: string;
  codec?: string;
  sampleFormat?: string;
  audioBitrate?: number; // 实时音频码率（bps，来自 mpv audio-bitrate）
}

export interface PlayerLog {
  level: 'debug' | 'info' | 'warn' | 'error';
  module: string;
  message: string;
}

export interface ProxyLeaseStatus {
  leaseId: string;
  state: 'acquired' | 'renewed' | 'releaseRequested' | 'released' | 'expired' | 'cleanupFailed';
  epoch: number;
  retryable: boolean;
}

export interface StreamingConfig {
  kind: 'hls' | 'dash';
  networkRecovery: boolean;
  segmentTimelineEnabled: boolean;
}

export interface PlayerEvent {
  type: PlayerEventType;
  sequence: number;
  eventEpoch?: number;
  surfaceGeneration?: number;
  state?: PlayerState;
  positionMs?: number;
  durationMs?: number;
  percent?: number;
  paused?: boolean;
  tracks?: PlayerTrack[];
  params?: VideoParams | AudioParams;
  lease?: ProxyLeaseStatus;
  streamingConfig?: StreamingConfig;
  log?: PlayerLog;
  error?: PlayerError;
  // 原生状态字符串。首次播放为 "playing"（SDK 转 playing 并触发 firstFrame）；
  // 恢复播放为 "resumed"（SDK 转 playing 但不重复 firstFrame）。消费方若直接处理
  // message，须同时处理 "playing" 与 "resumed"，否则恢复播放后播放态可能不更新
  // （如 _isPlaying 卡 false 导致无法暂停）。
  message?: string;
  // 当前播放位置对应的字幕纯文本（已去除 ASS/SRT 标记），来自 mpv "sub-text"
  // 属性；空字符串表示当前无字幕命中。与视频帧内是否真正合成字幕像素无关，
  // 供消费方（entry 调试页、vidall-tv 等）自行绘制字幕 UI 时使用。
  subtitleText?: string;
}

// SW 软件渲染帧数据（模拟器等无 GL 环境下的 PixelMap 回调路径）。
// data 为 RGBA 紧凑排列的 ArrayBuffer，宽高由 width/height 描述。
// 消费方可创建 PixelMap 并写入 Image 组件显示。
export interface FrameData {
  width: number;
  height: number;
  data: ArrayBuffer;
}
