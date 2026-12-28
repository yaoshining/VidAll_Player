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
function validateExternalAudio(_a:ExternalAudio):void {}
function validateExternalSubtitle(_a:ExternalSubtitle):void {}
class Harness {
  mediaRequest=1;loadedRequest=1;sourceWebDavTrusted=false;tracks:PlayerTrack[]=[];
  released=false;calls=0;published=0;pending=0;permanent=false;cancel=false;
  stateMachine={getReleasePhase:()=>this.released?'closed':'open'};
  nativeBridge={
    addExternalAudio:async (_uri:string)=>this.submit(),
    addExternalSubtitle:async (_uri:string)=>this.submit()
  };
  async submit():Promise<void> {this.calls++;if(this.permanent)throw new PlayerFailure('FAILED');
    if(this.pending>0){this.pending--;if(this.cancel)this.mediaRequest++;throw new PlayerFailure('WEBDAV_TLS_SOURCE_PENDING');}}
  enqueue(_label:string,fn:()=>Promise<void>):Promise<void> {return Promise.resolve().then(fn);}
  requireActiveSessionState(_name:string):void {}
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
console.log('PASS actual external track pending-ready retry, generation cancel and no phantom track');
'''.replace('METHODS','\n'.join(extract(x) for x in ['  addExternalAudio(', '  addExternalSubtitle(', '  private async submitExternalTrack(']))
with tempfile.TemporaryDirectory() as td:
    f=Path(td)/'test.ts';f.write_text(ts)
    subprocess.run(['node','--experimental-strip-types',str(f)],check=True)
