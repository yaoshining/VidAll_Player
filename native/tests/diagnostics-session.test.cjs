// 主机侧执行真实 ETS 会话代码；仅替换设备 NAPI 模块，不能替代真机验证。
const assert = require('node:assert/strict');
const fs = require('node:fs');
const Module = require('node:module');
const ts = require(process.env.TYPESCRIPT_PATH || '/Applications/DevEco-Studio.app/Contents/plugins/codelinter/node_modules/typescript');
const original = Module._load;
Module._load = function(name, parent, main) {
  if (name === 'libvidall_player_native.so') return { __esModule:true,default:{getRuntimeStatus:()=>JSON.stringify({state:'ready'})} };
  if (name === '@kit.ArkTS') return {util:{}};
  if (name === '../native/nativeBridge') return { createNativePlayerBridge: () => { throw Error('mock required'); } };
  return original.call(this, name, parent, main);
};
require.extensions['.ets'] = (module, file) => module._compile(ts.transpileModule(fs.readFileSync(file, 'utf8'), {
  compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020 }
}).outputText, file);
const { PlayerSession } = require('../../packages/vidall-player/src/main/ets/internal/playerSession.ets');
const tick = () => new Promise(resolve => setImmediate(resolve));
async function main() {
  const path = require('node:path');
  const specs = fs.readFileSync(path.join(__dirname, '../diagnostics/properties.inc'), 'utf8');
  const declaration = fs.readFileSync(path.join(__dirname, '../../packages/vidall-player/src/main/ets/public/diagnostics.ets'), 'utf8');
  const nativeKeys = [...specs.matchAll(/\{"([^"\n]+)"/g)].map(m => m[1]);
  const apiFields = declaration.split('export interface PlayerDiagnosticsFields {')[1].split('}')[0];
  const publicKeys = [...apiFields.matchAll(/  (\w+): DiagnosticField/g)].map(m => m[1]);
  assert.deepEqual([...nativeKeys, 'renderBackend', 'surfaceWidth', 'surfaceHeight'].sort(), publicKeys.sort());
  let reads = 0, complete;
  const bridge = new Proxy({
    subscribe: () => () => {},
    getDiagnostics: () => { reads++; return new Promise(resolve => { complete = resolve; }); }
  }, { get: (o, key) => o[key] || (() => Promise.resolve()) });
  const player = new PlayerSession(undefined, bridge);
  let events = []; player.subscribe(e => events.push(e));
  await tick(); assert.equal(reads, 0);
  const a = player.getDiagnostics(), b = player.getDiagnostics();
  await tick(); assert.equal(reads, 1);
  complete({ schemaVersion: 1, fields: {} });
  assert.deepEqual(await a, await b);
  assert.equal(events.length, 0);
  for (const mutate of [
    () => player.attachSurface({ componentId: 'x', generation: 1, width: 1920, height: 1080 }),
    () => player.resizeSurface({ componentId: 'x', generation: 1, width: 1280, height: 720 }),
    () => player.detachSurface(1),
    () => player.load({kind:'https',uri:'https://example.test/video'}),
    () => player.stop()
  ]) {
    const pending = player.getDiagnostics();
    const rejection = assert.rejects(pending, /DIAGNOSTICS_STALE/);
    await tick(); const change = mutate();
    complete({schemaVersion:1,fields:{}});
    await rejection; await change;
  }
  for (let i = 0; i < 30; i++) {
    const snapshot = player.getDiagnostics(); await tick();
    complete({schemaVersion:1,fields:{}}); await snapshot;
  }
  const stoppedReads = reads; await tick(); await tick(); assert.equal(reads, stoppedReads);
  const pending = player.getDiagnostics();
  const stale = assert.rejects(pending, /DIAGNOSTICS_STALE/);
  await tick(); await player.release(); complete({schemaVersion:1,fields:{}}); await stale;
  await assert.rejects(player.getDiagnostics(), /DIAGNOSTICS_RELEASED/);
  const failed = new PlayerSession(undefined, new Proxy({subscribe:()=>()=>{},getDiagnostics:()=>Promise.reject(Error('read failed'))}, {get:(o,k)=>o[k]||(()=>Promise.resolve())}));
  let errors=0; failed.subscribe(e=>{if(e.type==='error')errors++;});
  await assert.rejects(failed.getDiagnostics(), /read failed/); assert.equal(errors,0);
  await assert.rejects(failed.getDiagnostics(), /read failed/); await failed.release();
  // 通过真实 PlayerSession 入口测试 DV v1 扩展；NAPI 仍是 mock，不代表真机 FEL 通过。
  let dvNotify;
  const dvEvents = [];
  const dvSession = new PlayerSession({eventListener: event => {
    if (event.type === 'videoParams') dvEvents.push(event);
  }}, new Proxy({subscribe: cb => { dvNotify = cb; return () => {}; }},
    {get: (target, key) => target[key] || (() => Promise.resolve())}));
  await dvSession.attachSurface({componentId:'dv-surface',generation:1,width:1920,height:1080});
  await dvSession.load({kind:'localFile',uri:'file:///synthetic-dv.mkv'});
  const wire = backend => ['3840x2160','ohcodec','p010','10','bt.2020','pq','dolbyvision',
    'HDR','24','0','1.778','0','limited','8000000', backend].join('|');
  const emit = (message, sequence, eventEpoch = 1, surfaceGeneration = 1) =>
    dvNotify({type:'videoParams',message,sequence,eventEpoch,surfaceGeneration});
  const valid = '|dv1|7|6|1|1|FEL|1|HDR10';
  emit(wire('vulkan'),1);
  assert.equal(dvEvents.at(-1).params.dolbyVision,undefined,'旧 native 没有扩展时不得靠 dolbyvision 色矩阵推断');
  emit(wire('vulkan')+valid,2);
  assert.deepEqual(dvEvents.at(-1).params.dolbyVision,{profile:7,baseLayerCompatibilityId:6,rpuApplied:true,
    enhancementLayerPresent:true,enhancementLayerType:'FEL',enhancementLayerApplied:true,outputDynamicRange:'HDR10'});
  assert.equal(dvEvents.at(-1).surfaceGeneration,1);
  emit(wire('opengles')+valid,3);
  assert.equal(dvEvents.at(-1).params.dolbyVision,undefined,'非 Vulkan 不得声称完整 FEL');
  emit(wire('vulkan')+'|dv1|7|6|1|1|MEL|0|SDR',4);
  assert.equal(dvEvents.at(-1).params.dolbyVision.enhancementLayerApplied,false);
  assert.equal(dvEvents.at(-1).params.dolbyVision.enhancementLayerType,'MEL');
  emit(wire('vulkan')+'|dv1|5|0|1|0||0|SDR',5);
  assert.equal(dvEvents.at(-1).params.dolbyVision.baseLayerCompatibilityId,0);
  emit(wire('vulkan')+'|dv1|8|4|1|0||0|HLG',6);
  assert.equal(dvEvents.at(-1).params.dolbyVision.outputDynamicRange,'HLG');
  emit(wire('vulkan')+'|dv1|7|6||1|||unknown',7);
  assert.equal(dvEvents.at(-1).params.dolbyVision.rpuApplied,undefined,'未知不等于 false');
  assert.equal(dvEvents.at(-1).params.dolbyVision.enhancementLayerApplied,undefined);
  for (const [i, suffix] of ['|dv1|7|6|1|0|FEL|1|HDR10','|dv1|7|6|0|1|FEL|1|HDR10',
    '|dv1|7|6|1|1|FEL|1|DOLBY_VISION','|dv1|7|99|1|1|FEL|1|HDR10',
    '|dv2|7|6|1|1|FEL|1|HDR10','|dv1|7|6|1|1|FEL|1',
    '|dv1|7|6|true|1|FEL|1|HDR10'].entries()) {
    emit(wire('vulkan')+suffix,8+i);
    assert.equal(dvEvents.at(-1).params.dolbyVision,undefined,'不一致、未知版次或截短快照必须拒绝');
  }
  const count = dvEvents.length;
  emit(wire('vulkan')+valid,30,0,1);
  emit(wire('vulkan')+valid,31,1,0);
  assert.equal(dvEvents.length,count,'拒绝过期媒体代与 Surface');
  await dvSession.load({kind:'localFile',uri:'file:///next-dv.mkv'});
  emit(wire('vulkan')+valid,32,1,1);
  assert.equal(dvEvents.length,count,'切源拒绝旧 DV 快照');
  emit(wire('vulkan'),1,2,1);
  assert.equal(dvEvents.at(-1).params.dolbyVision,undefined,'下一媒体无数据不得沿用旧结果');
  await dvSession.release();
  emit(wire('vulkan')+valid,2,2,1);
  assert.equal(dvEvents.at(-1).params.dolbyVision,undefined,'释放后不得派发');
  let nativeEvent;
  const frames=[];
  const surfacePlayer=new PlayerSession({eventListener:e=>frames.push(e)},new Proxy({subscribe:cb=>{nativeEvent=cb;return()=>{};}},{get:(o,k)=>o[k]||(()=>Promise.resolve())}));
  await surfacePlayer.attachSurface({componentId:'new-surface',generation:2,width:640,height:360});
  await surfacePlayer.load({kind:'localFile',uri:'file:///synthetic.mp4'});
  const epoch=1;
  nativeEvent({type:'state',message:'preparing',eventEpoch:epoch,surfaceGeneration:2,sequence:1});
  nativeEvent({type:'state',message:'playing',eventEpoch:epoch,surfaceGeneration:1,sequence:2});
  assert.equal(frames.filter(e=>e.type==='firstFrame').length,0);
  nativeEvent({type:'state',message:'playing',eventEpoch:epoch,surfaceGeneration:2,sequence:3});
  assert.equal(frames.find(e=>e.type==='firstFrame')?.surfaceGeneration,2);
  nativeEvent({type:'state',message:'completed',eventEpoch:epoch-1,surfaceGeneration:2,sequence:4});
  nativeEvent({type:'state',message:'completed',eventEpoch:epoch,surfaceGeneration:1,sequence:5});
  assert.equal(frames.filter(e=>e.state==='completed').length,0);
  nativeEvent({type:'state',message:'completed',eventEpoch:epoch,surfaceGeneration:2,sequence:6});
  assert.equal(frames.filter(e=>e.state==='completed').length,1,'真实native EOF必须交付公开completed');
  nativeEvent({type:'state',message:'completed',eventEpoch:epoch,surfaceGeneration:2,sequence:7});
  assert.equal(frames.filter(e=>e.state==='completed').length,1);
  await surfacePlayer.release();
  nativeEvent({type:'state',message:'completed',eventEpoch:epoch,surfaceGeneration:2,sequence:8});
  assert.equal(frames.filter(e=>e.state==='completed').length,1);
  let bufferingNative;const bufferingEvents=[];
  const bufferingPlayer=new PlayerSession({eventListener:e=>bufferingEvents.push(e)},new Proxy({subscribe:cb=>{bufferingNative=cb;return()=>{};}},{get:(o,k)=>o[k]||(()=>Promise.resolve())}));
  await bufferingPlayer.attachSurface({componentId:'buffered',generation:1,width:640,height:360});await bufferingPlayer.load({kind:'localFile',uri:'file:///synthetic.mp4'});
  bufferingNative({type:'state',message:'preparing',eventEpoch:1,surfaceGeneration:1,sequence:1});
  bufferingNative({type:'state',message:'playing',eventEpoch:1,surfaceGeneration:1,sequence:2});bufferingPlayer.reportBuffering(true);
  bufferingNative({type:'state',message:'completed',eventEpoch:1,surfaceGeneration:1,sequence:3});
  assert.equal(bufferingEvents.filter(e=>e.state==='completed').length,1,'buffering正常EOF仍交付completed');await bufferingPlayer.release();
  // 极短视频结束时首帧回调可能还在队列里。
  let shortEvent;
  const shortStates = [];
  const shortFrames = [];
  const shortPlayer = new PlayerSession({eventListener: event => {
    if (event.type === 'state') shortStates.push(event.state);
    if (event.type === 'firstFrame') shortFrames.push(event);
  }},
    new Proxy({subscribe: cb => { shortEvent = cb; return () => {}; }},
      {get: (target, key) => target[key] || (() => Promise.resolve())}));
  await shortPlayer.attachSurface({componentId:'short', generation:1, width:640, height:360});
  await shortPlayer.load({kind:'localFile', uri:'file:///short.mp4'});
  for (const [index, message] of ['preparing', 'completed', 'playing', 'playing'].entries()) {
    shortEvent({type:'state', message, sequence:index + 1, eventEpoch:1, surfaceGeneration:1});
  }
  assert.equal(shortStates.filter(state => state === 'completed').length, 1);
  assert.equal(shortStates[shortStates.length - 1], 'completed');
  assert.equal(shortFrames.length, 1, '片尾之后送达的真实首帧应交付一次');
  assert.equal(shortFrames[0].surfaceGeneration, 1);
  await shortPlayer.release();
  for (const action of ['stop', 'release', 'load']) {
    let notify;
    const states = [];
    const next = {kind:'localFile', uri:'file:///next.mp4'};
    const stub = new Proxy({subscribe: cb => { notify = cb; return () => {}; }},
      {get: (target, key) => target[key] || (() => Promise.resolve())});
    const session = new PlayerSession({eventListener: event => states.push(event.state)}, stub);
    await session.attachSurface({componentId:'surface', generation:1, width:640, height:360});
    await session.load(next);
    const state = (message, sequence) => notify({type:'state', message, sequence, eventEpoch:1, surfaceGeneration:1});
    state('preparing', 1);
    state('playing', 2);
    const pendingAction = action === 'load' ? session.load(next) : session[action]();
    state('completed', 3);
    await pendingAction;
    assert(!states.includes('completed'), action + ' 请求后到达的 EOF 不得启动下一集');
    if (action !== 'release') await session.release();
  }
  for (const action of ['rebind', 'stop', 'load', 'release', 'stopBeforeRebind']) {
    let notify;
    const events = [];
    const bridge = new Proxy({subscribe: cb => { notify = cb; return () => {}; }},
      {get: (target, key) => target[key] || (() => Promise.resolve())});
    const session = new PlayerSession({eventListener: event => events.push(event)}, bridge);
    const surface = {componentId:'first', generation:1, width:640, height:360};
    const media = {kind:'localhostProxy', uri:'http://127.0.0.1/media.mp4', proxyLeaseId:'test-lease'};
    await session.attachSurface(surface);
    await session.load(media);
    notify({type:'state', message:'preparing', sequence:1, eventEpoch:1, surfaceGeneration:1});
    await session.detachSurface(1);
    notify({type:'fileEnd', message:'completed', sequence:2, eventEpoch:1, surfaceGeneration:0});
    assert(!events.some(e => e.state === 'completed'));
    if (action === 'stop') await session.stop();
    if (action === 'load') await session.load(media);
    if (action === 'release') { await session.release(); continue; }
    const rebinding = session.attachSurface({...surface, generation:2});
    const stopping = action === 'stopBeforeRebind' ? session.stop() : Promise.resolve();
    await Promise.all([rebinding, stopping]);
    const ended = events.filter(e => e.state === 'completed').length;
    assert.equal(ended, action === 'rebind' ? 1 : 0);
    if (ended) {
      await session.stop();
      await session.stop();
      assert.equal(events.filter(e => e.lease?.state === 'releaseRequested').length, 1);
    }
    await session.release();
  }
  console.log('诊断会话：并发合并、生命周期过期、释放后拒绝、错误隔离通过');
}
main().catch(e => {console.error(e);process.exitCode=1;});
