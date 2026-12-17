// 固定 MediaSource 的 Basic 解码契约与仅 SMB 可使用 URI userinfo 的行为。

import { util } from '@kit.ArkTS';
import { MediaSource } from '@vidall/player';
import { extractSmbCredentials, SmbCredentials } from '../../src/main/ets/native/nativeBridge';
import { validateMediaSource } from '../../src/main/ets/internal/inputValidator';

function basicAuthorization(username: string, password: string): string {
  const bytes = new util.TextEncoder('utf-8').encode(`${username}:${password}`);
  return `Basic ${new util.Base64Helper().encodeToStringSync(bytes)}`;
}

function assertCredentials(actual: SmbCredentials, expectedUsername: string, expectedPassword: string, context: string): void {
  if (actual.username !== expectedUsername || actual.password !== expectedPassword) {
    throw new Error(`${context}: SMB 凭据不符合预期`);
  }
}

// ══════════════════════════════════════════════════════════════════
// 1. 非 SMB 源（https）：即便携带 authorization header 也不应被当作 SMB 凭据解析
// ══════════════════════════════════════════════════════════════════
export async function extractSmbCredentials_nonSmbSourceReturnsEmpty(): Promise<void> {
  const source: MediaSource = {
    kind: 'https',
    uri: 'https://fixture.invalid/video.mp4',
    headers: { authorization: basicAuthorization('alice', 'secret') }
  };
  assertCredentials(extractSmbCredentials(source), '', '', 'non-smb source');
}

// ══════════════════════════════════════════════════════════════════
// 2. 匿名 SMB：无 headers 时视为匿名共享，不报错，返回空用户名/密码
// ══════════════════════════════════════════════════════════════════
export async function extractSmbCredentials_anonymousSmbReturnsEmpty(): Promise<void> {
  const source: MediaSource = { kind: 'smb', uri: 'smb://fixture.invalid/share/video.mp4' };
  assertCredentials(extractSmbCredentials(source), '', '', 'anonymous smb without headers');
}

// ══════════════════════════════════════════════════════════════════
// 3. 认证 SMB：从 Basic Authorization header 正确解码出用户名/密码
// ══════════════════════════════════════════════════════════════════
export async function extractSmbCredentials_decodesBasicAuthorization(): Promise<void> {
  const source: MediaSource = {
    kind: 'smb',
    uri: 'smb://fixture.invalid/share/video.mp4',
    headers: { authorization: basicAuthorization('nasuser', 'nas:pass') }
  };
  assertCredentials(extractSmbCredentials(source), 'nasuser', 'nas:pass', 'authenticated smb');
}

// ══════════════════════════════════════════════════════════════════
// 4. header 名称大小写不敏感（"Authorization" 与 "authorization" 等价）
// ══════════════════════════════════════════════════════════════════
export async function extractSmbCredentials_headerNameCaseInsensitive(): Promise<void> {
  const source: MediaSource = {
    kind: 'smb',
    uri: 'smb://fixture.invalid/share/video.mp4',
    headers: { Authorization: basicAuthorization('用户', '例:密码').replace('Basic', 'bAsIc') }
  };
  assertCredentials(extractSmbCredentials(source), '用户', '例:密码', 'case-insensitive header lookup');
}

export async function validateMediaSource_allowsUserinfoOnlyForSmb(): Promise<void> {
  validateMediaSource({ kind: 'smb', uri: 'smb://us%40er:p%3Ass@[::1]:1445/share/中文%23.mkv' });
  let rejected: boolean = false;
  try {
    validateMediaSource({ kind: 'https', uri: 'https://user:pass@fixture.invalid/video.mkv' });
  } catch (_) {
    rejected = true;
  }
  if (!rejected) throw new Error('HTTPS userinfo 必须保持禁用');
}

// ══════════════════════════════════════════════════════════════════
// 5. 非法 Basic Authorization（无法 Base64 解码/无冒号分隔）应安全降级为匿名，
//    而不是抛出异常导致 load() 失败
// ══════════════════════════════════════════════════════════════════
export async function extractSmbCredentials_malformedAuthorizationFallsBackToAnonymous(): Promise<void> {
  const missingColon: MediaSource = {
    kind: 'smb',
    uri: 'smb://fixture.invalid/share/video.mp4',
    headers: { authorization: `Basic ${new util.Base64Helper().encodeToStringSync(new util.TextEncoder('utf-8').encode('nocolonhere'))}` }
  };
  assertCredentials(extractSmbCredentials(missingColon), '', '', 'missing colon separator');

  const notBasicScheme: MediaSource = {
    kind: 'smb',
    uri: 'smb://fixture.invalid/share/video.mp4',
    headers: { authorization: 'Bearer some-token' }
  };
  assertCredentials(extractSmbCredentials(notBasicScheme), '', '', 'non-Basic scheme');

  const invalidBase64: MediaSource = {
    kind: 'smb',
    uri: 'smb://fixture.invalid/share/video.mp4',
    headers: { authorization: 'Basic ***not-valid-base64***' }
  };
  assertCredentials(extractSmbCredentials(invalidBase64), '', '', 'invalid base64 payload');
}
