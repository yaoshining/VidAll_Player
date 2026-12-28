"""Compile actual C++ encoder and exercise extracted ArkTS metadata parser via TS stripping.
Host-only semantic fixture, not a DevEco compilation or target acceptance."""
import json,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
src=(ROOT/'packages/vidall-player/src/main/cpp/napi_init.cpp').read_text()
def extract(s, marker):
    start=s.index(marker); i=s.index('{',start)+1; depth=1
    while depth:
        depth+=(s[i]=='{')-(s[i]=='}'); i+=1
    return s[start:i]
cpp=r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
enum { MPV_FORMAT_INT64=1, MPV_FORMAT_STRING, MPV_FORMAT_FLAG, MPV_FORMAT_DOUBLE, MPV_FORMAT_NODE_MAP, MPV_FORMAT_NODE_ARRAY };
struct mpv_node_list;
struct mpv_node { int format=0; union {int64_t int64; const char* string; int flag; double double_; mpv_node_list* list;}u{}; };
struct mpv_node_list { int num; mpv_node* values; const char** keys; };
static mpv_node I(int64_t v){mpv_node n;n.format=MPV_FORMAT_INT64;n.u.int64=v;return n;}
static mpv_node S(const char* v){mpv_node n;n.format=MPV_FORMAT_STRING;n.u.string=v;return n;}
static mpv_node D(double v){mpv_node n;n.format=MPV_FORMAT_DOUBLE;n.u.double_=v;return n;}
/* ENCODER */
static std::string run(std::vector<const char*> keys,std::vector<mpv_node> values){
    mpv_node_list map={(int)keys.size(),values.data(),keys.data()};
    mpv_node entry;entry.format=MPV_FORMAT_NODE_MAP;entry.u.list=&map;
    mpv_node_list arr={1,&entry,nullptr};mpv_node root;root.format=MPV_FORMAT_NODE_ARRAY;root.u.list=&arr;
    return EncodeTrackList(&root);
}
int main(){
    auto a=run({"id","type","ff-index","demux-channel-count","demux-channels","demux-samplerate","demux-bitrate"},{I(7),S("audio"),I(0),I(6),S("5.1(side)"),I(48000),I(640000)});
    auto b=run({"id","type","ff-index","demux-channel-count","demux-channels","demux-samplerate","demux-bitrate"},{I(7),S("audio"),I(0),I(8),S("7.1"),I(48000),I(640000)});
    assert(a!=b);
    auto c=run({"id","type","ff-index","demux-channels"},{I(7),S("audio"),I(-1),S("5.1")});
    auto d=run({"id","type","demux-channels"},{I(7),S("audio"),D(2)});
    auto e=run({"id","type","demux-channels"},{I(7),S("audio"),D(5.1)});
    auto f=run({"id","type","ff-index"},{I(3),S("sub"),I(0)});
    for(const auto& v:{a,b,c,d,e,f})std::cout<<v.substr(v.rfind('\x1f')+1)<<'\n';
}
'''.replace('/* ENCODER */',extract(src,'std::string EscapeJsonString(')+'\n'+extract(src,'std::string EncodeTrackList('))
ets=(ROOT/'packages/vidall-player/src/main/ets/internal/playerSession.ets').read_text()
method=extract(ets,'  private mergeNativeTracksJson(')+'\n'+extract(ets,'  private emitTracks()')
ts=r'''
type PlayerTrackKind='audio'|'video'|'subtitle';
type PlayerTrack=Record<string,unknown>;
class Harness {
    tracks: PlayerTrack[]=[];
    nativeTrackIdMap=new Map<number,number>();
    events:Array<{tracks:PlayerTrack[]}> = [];
    stateMachine={emit:(event:{tracks:PlayerTrack[]})=>this.events.push(event)};
/* METHOD */
    run(records:Array<Record<string,Object>>):void {this.mergeNativeTracksJson(records,100000);this.emitTracks();}
}
const h=new Harness();
h.run([{id:7,type:'audio',ff_index:0,demux_channel_count:6,demux_channels:6,demux_channel_layout:'5.1(side)'},
       {id:8,type:'audio','ff-index':2,'demux-channels':'7.1'},
       {id:9,type:'audio',ff_index:-1,demux_channels:2},
       {id:10,type:'audio',ff_index:'0','demux-channels':'5.1'},
       {id:11,type:'audio',demux_channels:5.1},
       {id:3,type:'sub',ff_index:0}]);
const event=h.events[h.events.length-1];
console.log(JSON.stringify({tracks:h.tracks,ids:Array.from(h.nativeTrackIdMap.entries()),snapshot:event.tracks}));
'''.replace('/* METHOD */',method)
with tempfile.TemporaryDirectory() as td:
    p=Path(td);(p/'test.cpp').write_text(cpp)
    subprocess.run(['c++','-std=c++17','-Wall','-Wextra','-Werror',str(p/'test.cpp'),'-o',str(p/'test')],check=True)
    a,b,c,d,e,f=[json.loads(x)[0] for x in subprocess.check_output([str(p/'test')],text=True).splitlines()]
    assert a['id']==7 and a['ff_index']==0 and a['demux_channel_count']==a['demux_channels']==6 and a['demux_channel_layout']=='5.1(side)'
    assert a['demux_samplerate']==48000 and a['bitrate']==640000
    assert b['demux_channel_count']==8 and b['demux_channel_layout']=='7.1'
    assert 'ff_index' not in c and 'demux_channels' not in c and c['demux_channel_layout']=='5.1'
    assert d['demux_channel_count']==d['demux_channels']==2 and 'demux_channel_layout' not in d
    assert 'demux_channels' not in e and f['ff_index']==0
    (p/'test.ts').write_text(ts)
    out=json.loads(subprocess.check_output(['node','--experimental-strip-types',str(p/'test.ts')],text=True))
    a,b,c,d,e,f=out['tracks']
    assert a['id']==100007 and a['streamIndex']==0 and a['channels']==6 and a['channelLayout']=='5.1(side)'
    assert [100007,7] in out['ids'] # selection id never replaced by source stream index
    assert b['streamIndex']==2 and b['channelLayout']=='7.1' and 'channels' not in b
    assert 'streamIndex' not in c and c['channels']==2
    assert 'streamIndex' not in d and 'channels' not in d and d['channelLayout']=='5.1'
    assert 'channels' not in e and f['streamIndex']==0
    public=out['snapshot']
    assert public[0]['id']==100007 and public[0]['streamIndex']==0 and public[0]['channels']==6 and public[0]['channelLayout']=='5.1(side)'
    assert public[1]['streamIndex']==2 and 'streamIndex' not in public[2] and 'streamIndex' not in public[3] and public[5]['streamIndex']==0
print('PASS actual native encoder and extracted ArkTS parser metadata semantics (host only)')
