#!/usr/bin/env python3
"""测试实际 ArkTS 外挂提交/等待函数（类型擦除宿主，不是设备）。"""
from pathlib import Path
import subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
src=(ROOT/'packages/vidall-player/src/main/ets/internal/playerSession.ets').read_text()
def extract(marker):
    at=src.index(marker);i=src.index('{',at)+1;depth=1
    while depth:
        depth+=(src[i]=='{')-(src[i]=='}');i+=1
    return src[at:i]
ts=r'''
import assert from 'node:assert/strict';
class PlayerFailure extends Error {
  playerError: {code:string};
  constructor(code:string) {super(code);this.playerError={code};}
}
function lifecycleFailure(code:string,_msg:string):PlayerFailure {return new PlayerFailure(code);}
type ExternalAudio={uri:string,title?:string,language?:string};
type ExternalSubtitle={uri:string,title?:string,format?:string};
type PlayerTrack=Record<string,unknown>;
type MediaSource={kind:string,uri:string,webDavHttpsTrust?:unknown,webDavHttpsPolicy?:unknown,externalAudio?:ExternalAudio[],externalSubtitles?:ExternalSubtitle[],proxyLeaseId?:string};
type PlayerLoadIdentity={sessionId:string,loadGeneration:string};
function validateMediaSource(_s:MediaSource):void {}
function playerTerminalError(_a:number,_b:boolean):undefined {return undefined;}
function redactError(obj:unknown):unknown {return obj;}
function validateExternalAudio(_a:ExternalAudio):void {}
function validateExternalSubtitle(_a:ExternalSubtitle):void {}
class Harness {
  mediaRequest=1;loadedRequest=1;failedMediaRequest=-2;sourceWebDavTrusted=false;tracks:PlayerTrack[]=[];
  released=false;calls=0;published=0;pending=0;permanent=false;cancel=false;
  state='playing';source:MediaSource|undefined={kind:'https',uri:'https://example.test/a.mkv'};
  diagnosticsRevision=0;pendingFileEnd?:unknown;firstFrameDelivered=false;lastPositionEmitAtMs=0;leaseEpoch=0;
  resumeState?:string;runtimeGeneration=1;compatible=false;
  held?:Promise<void>;holdLoad?:Promise<void>;
  recovery={recordFailure:(_a:unknown)=>{},clear:()=>{}};
  leases={track:(_a:string,_b:string,_c:number)=>undefined};
  releaseLeases(_reason:string):void {}
  emitLease(_x:unknown):void {}
  emitStreamingConfig(_x:string):void {}
  abortActiveMedia(_reason:string):void {this.tracks=[];this.state='idle';}
  stateMachine={getReleasePhase:()=>this.released?'closed':'open',getState:()=>this.state,
    transition:(s:string)=>{this.state=s;},emit:(_x:unknown)=>{},advanceEventEpoch:()=>2};
  nativeBridge={
    addExternalAudio:async (_uri:string)=>this.submit(),
    addExternalSubtitle:async (_uri:string)=>this.submit(),
    load:async (_s:MediaSource,_n:number,_i?:unknown)=>{this.state='preparing';if(this.holdLoad!==undefined)await this.holdLoad;}
  };
  async submit():Promise<void> {this.calls++;if(this.permanent)throw new PlayerFailure('FAILED');
    if(this.pending>0){this.pending--;if(this.cancel)this.mediaRequest++;throw new PlayerFailure('WEBDAV_TLS_SOURCE_PENDING');}
    if(this.held!==undefined)await this.held;}
  tail:Promise<void>=Promise.resolve();
  enqueue(_label:string,fn:()=>Promise<void>):Promise<void> {
    const job=this.tail.then(fn);this.tail=job.catch(()=>{});return job;
  }
  requireActiveSessionState(_name:string):void {
    if(this.source===undefined||!['preparing','playing','paused','buffering'].includes(this.state))throw new PlayerFailure('INVALID_STATE');
  }
  emitTracks():void {this.published++;}
  nextTrackId():number {return this.tracks.length+1;}
  METHODS
}
let h=new Harness();h.pending=1;await h.addExternalAudio({uri:'https://example.test/sound.wav'});
assert.equal(h.calls,2);assert.equal(h.tracks.length,1);assert.equal(h.published,1);
h=new Harness();h.pending=3;h.cancel=true;await assert.rejects(h.addExternalSubtitle({uri:'https://example.test/a.srt'}));
assert.equal(h.calls,1);assert.equal(h.tracks.length,0);assert.equal(h.published,0);
h=new Harness();h.permanent=true;await assert.rejects(h.addExternalAudio({uri:'https://example.test/a.wav'}));
assert.equal(h.calls,1);assert.equal(h.tracks.length,0);
h=new Harness();h.sourceWebDavTrusted=true;await assert.rejects(h.addExternalSubtitle({uri:'https://example.test/a.srt'}));
assert.equal(h.calls,0);assert.equal(h.tracks.length,0);

function hold():{promise:Promise<void>,release:()=>void} {
  let release=()=>{};const promise=new Promise<void>(r=>{release=r;});return {promise,release};
}
async function tick():Promise<void>{await new Promise<void>(r=>setTimeout(r,0));}
for(const kind of ['audio','subtitle']){
  h=new Harness();const g=hold();h.held=g.promise;
  h.tracks.push({id:99});const p=kind==='audio'?h.addExternalAudio({uri:'https://example.test/sound.wav'}):h.addExternalSubtitle({uri:'https://example.test/a.srt'});
  await tick();assert.equal(h.calls,1);h.reportNetworkFailure(new PlayerFailure('NETWORK'));const published=h.published;
  g.release();await assert.rejects(p);assert.equal(h.tracks.length,0);assert.equal(h.published,published);assert.equal(h.state,'error');
}
// Native Promise 已成功，helper 检查之后、外层发布之前的微任务也必须拒绝。
h=new Harness();
h.nativeBridge.addExternalAudio=(_uri:string)=>{h.calls++;const done=Promise.resolve();
  queueMicrotask(()=>queueMicrotask(()=>h.reportNetworkFailure(new PlayerFailure('NETWORK'))));return done;};
await assert.rejects(h.addExternalAudio({uri:'https://example.test/a.wav'}));
assert.equal(h.tracks.length,0);assert.equal(h.published,0);
h=new Harness();h.pending=3;const retry=h.addExternalAudio({uri:'https://example.test/sound.wav'});
await tick();h.reportNetworkFailure(new PlayerFailure('NETWORK'));await assert.rejects(retry);assert.equal(h.calls,1);
for(const kind of ['audio','subtitle']){
  h=new Harness();const g=hold();h.held=g.promise;
  const source:MediaSource={kind:'https',uri:'https://example.test/example.mkv'};
  if(kind==='audio')source.externalAudio=[{uri:'https://example.test/a.wav'}];else source.externalSubtitles=[{uri:'https://example.test/a.srt'}];
  const p=h.load(source);await tick();assert.equal(h.calls,1);h.reportNetworkFailure(new PlayerFailure('NETWORK'));const published=h.published;
  g.release();await assert.rejects(p);assert.equal(h.tracks.length,0);assert.equal(h.published,published);
}
h=new Harness();const loading=hold();h.holdLoad=loading.promise;
const sourceBefore=h.source;const p=h.load({kind:'https',uri:'https://example.test/next.mkv',externalAudio:[{uri:'https://example.test/a.wav'}]});
await tick();h.reportNetworkFailure(new PlayerFailure('NETWORK'));loading.release();await assert.rejects(p);
assert.equal(h.calls,0);assert.equal(h.source,sourceBefore);assert.equal(h.tracks.length,0);
h=new Harness();await h.load({kind:'https',uri:'https://example.test/next.mkv',externalAudio:[{uri:'https://example.test/a.wav'}]});
assert.equal(h.calls,1);assert.equal(h.tracks.length,1);

for(const fail of [false,true]){
  h=new Harness();const g=hold();h.holdLoad=g.promise;
  const first=h.load({kind:'https',uri:'https://example.test/first.mkv'});await tick();
  const next=h.load({kind:'https',uri:'https://example.test/next.mkv',externalAudio:[{uri:'https://example.test/a.wav'}]});
  if(fail)h.reportNetworkFailure(new PlayerFailure('NETWORK'));
  h.holdLoad=undefined;g.release();
  if(fail)await assert.rejects(first);else await first;
  await next;assert.equal(h.calls,1);assert.equal(h.tracks.length,1);assert.equal(h.source?.uri,'https://example.test/next.mkv');
}
console.log('PASS actual external track pending-ready retry, generation cancel, network failure and no late publication');
'''.replace('METHODS','\n'.join(extract(x) for x in ['  load(source:', '  addExternalAudio(', '  addExternalSubtitle(', '  private requireCurrentMediaRequest(', '  private async submitExternalTrack(', '  reportNetworkFailure(']))
with tempfile.TemporaryDirectory() as td:
    f=Path(td)/'test.ts';f.write_text(ts)
    subprocess.run(['node','--experimental-strip-types',str(f)],check=True)
