import { DolbyVisionObservation } from '../public/types';

// v1 后缀只接受 native 生产端已按媒体/Surface 代隔离的快照。
// 不从色差矩阵、源 HDR 标记或渲染器的配置值推断已应用的动态元数据。
export function parseDolbyVisionObservation(parts: string[], backend?: string): DolbyVisionObservation | undefined {
  if (parts.length !== 23 || parts[15] !== 'dv1') return undefined;
  const profile = parts[16];
  const compatibility = parts[17];
  const rpu = parts[18];
  const elPresent = parts[19];
  const elType = parts[20];
  const elApplied = parts[21];
  const output = parts[22];
  if ((profile !== '' && (!/^[1-9][0-9]{0,2}$/.test(profile) || Number(profile) > 127)) ||
    (compatibility !== '' && (!/^(0|[1-9][0-9]?)$/.test(compatibility) || Number(compatibility) > 15))) {
    return undefined;
  }
  if ((rpu !== '' && rpu !== '0' && rpu !== '1') ||
    (elPresent !== '' && elPresent !== '0' && elPresent !== '1') ||
    (elApplied !== '' && elApplied !== '0' && elApplied !== '1')) return undefined;
  if (elType !== '' && elType !== 'MEL' && elType !== 'FEL') return undefined;
  // 本版没有端到端原生 DV 输出证明，禁止从 native 字符串直接上报 DOLBY_VISION。
  if (output !== '' && output !== 'SDR' && output !== 'HDR10' && output !== 'HLG' && output !== 'unknown') return undefined;
  if (profile === '' && compatibility !== '') return undefined;
  if (rpu === '1' && backend !== 'vulkan') return undefined;
  if (elPresent === '1' && profile !== '' && profile !== '7') return undefined;
  if (elType !== '' && ((profile !== '' && profile !== '7') || elPresent !== '1')) return undefined;
  // FEL 已应用必须有显式存在、FEL 类型及 RPU 应用证据；仅存在 EL 不等于合成。
  if (elApplied === '1' && (elPresent !== '1' || elType !== 'FEL' || rpu !== '1' || backend !== 'vulkan')) return undefined;
  if (profile === '' && compatibility === '' && rpu === '' && elPresent === '' &&
    elType === '' && elApplied === '' && output === '') return undefined;
  const result: DolbyVisionObservation = {};
  if (profile !== '') result.profile = Number(profile);
  if (compatibility !== '') result.baseLayerCompatibilityId = Number(compatibility);
  if (rpu !== '') result.rpuApplied = rpu === '1';
  if (elPresent !== '') result.enhancementLayerPresent = elPresent === '1';
  if (elType === 'MEL' || elType === 'FEL') result.enhancementLayerType = elType;
  if (elApplied !== '') result.enhancementLayerApplied = elApplied === '1';
  if (output === 'SDR' || output === 'HDR10' || output === 'HLG' || output === 'unknown') {
    result.outputDynamicRange = output;
  }
  return result;
}
