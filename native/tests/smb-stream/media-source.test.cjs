// 运行实际公开 Player 和 ArkTS bridge，只替代平台编解码器与 NAPI 边界。
const assert = require('node:assert/strict');
const fs = require('node:fs');
const Module = require('node:module');
const ts = require(process.env.TYPESCRIPT_PATH || '../../../scripts/test/normal-core/node_modules/typescript');
const loads = [];
const native = new Proxy({
  getRuntimeStatus: () => JSON.stringify({ state: 'ready' }),
  createSession: async () => ({ ok: true, handle: 17, code: 'OK' }),
  load: async (...args) => { loads.push(args); return { ok: true, handle: 17, code: 'OK' }; },
}, { get: (target, key) => target[key] || (() => ({ ok: true, handle: 17, code: 'OK' })) });
class Base64Helper {
  decodeSync(text) { return Uint8Array.from(atob(text), byte => byte.charCodeAt(0)); }
}
class PlatformTextDecoder extends TextDecoder {
  decodeToString(bytes) { return this.decode(bytes); }
}
const originalLoad = Module._load;
Module._load = function(name, parent, main) {
  if (name === 'libvidall_player_native.so') return { __esModule: true, default: native };
  if (name === '@kit.ArkTS') return { util: { Base64Helper, TextDecoder: PlatformTextDecoder } };
  return originalLoad.call(this, name, parent, main);
};
require.extensions['.ets'] = (mod, file) => mod._compile(ts.transpileModule(fs.readFileSync(file, 'utf8'), {
  compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020 },
}).outputText, file);
const { createPlayer } = require('../../../packages/vidall-player/src/main/ets/public/player.ets');
(async () => {
  const player = createPlayer();
  await player.attachSurface({ componentId: 'view', generation: 1, width: 10, height: 10 });
  const userinfo = 'smb://user:p%40ss@[::1]:1445/share/中文%23.mkv';
  await player.load({ kind: 'smb', uri: userinfo });
  assert.deepEqual(loads.at(-1).slice(1, 5), [userinfo, '', '', '']);
  const guest = 'smb://127.0.0.1/share/中文%23.mkv';
  const basic = Buffer.from('用户:示例:密码', 'utf8').toString('base64');
  await player.load({ kind: 'smb', uri: guest, headers: { Authorization: `bAsIc ${basic}` } });
  assert.deepEqual(loads.at(-1).slice(1, 5), [guest, '', '用户', '示例:密码']);
  await player.load({ kind: 'smb', uri: guest, headers: { Authorization: 'Basic !!!' } });
  assert.deepEqual(loads.at(-1).slice(1, 5), [guest, '', '', '']);
  await assert.rejects(player.load({ kind: 'https', uri: 'https://user:p@host/film.mkv' }),
    error => error.playerError.code === 'URL_USERINFO_FORBIDDEN');
  await player.load({ kind: 'https', uri: 'https://host/film.mkv', headers: { Authorization: 'Basic ZDph' } });
  assert.deepEqual(loads.at(-1).slice(2, 5), ['Authorization: Basic ZDph', '', '']);
  await player.release();
})().catch(error => { console.error(error); process.exitCode = 1; });
