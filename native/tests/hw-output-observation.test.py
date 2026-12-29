"""Compile actual source-extracted hardware binding/query, HAR wire and parser.
Host doubles only; actual OHCodec/Surface submit still needs target acceptance."""
import argparse,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
opts=argparse.ArgumentParser()
opts.add_argument('--mpv',type=Path,required=True)
args=opts.parse_args()
def extract(s,marker):
    at=s.index(marker);i=s.index('{',at)+1;depth=1
    while depth:
        depth+=(s[i]=='{')-(s[i]=='}');i+=1
    return s[at:i]
producer=(args.mpv/'player/client.c').read_text()
vo=(args.mpv/'video/out/vo.c').read_text()
gpu=(args.mpv/'video/out/vo_gpu_next.c').read_text()
window=(args.mpv/'video/out/ohos_common.c').read_text()
native=(ROOT/'packages/vidall-player/src/main/cpp/napi_init.cpp').read_text()
assert 'frame->hw_output_token = mp_hw_output_admit' in vo
assert vo.index('vo_hw_output_invalidate(vo, true);',vo.index('void vo_seek_reset(')) < vo.index('forget_frames(vo);',vo.index('void vo_seek_reset('))
acquire=extract(gpu,'static bool hwdec_acquire(')
assert acquire.index('slot_acquire(')<acquire.index('MP_HW_OUTPUT_OHCODEC_ACQUIRED')
draw=extract(gpu,'static bool draw_frame(')
assert draw.index('mp_hw_output_queue_stamp(frame->hw_output_token,') < draw.index('pl_queue_push(')
assert draw.index('mp_hw_output_queued_current(fp->hw_output_token, frame->hw_output_token,') < draw.index('pl_render_image_mix(') < draw.index('p->hw_output_rendered = valid')
assert 'mpi->host_session_id, mpi->host_load_generation' in draw and 'candidate->host_session_id, candidate->host_load_generation' in draw
assert 'fp->hw_output_frame_id, frame->frame_id' in draw
flip=extract(gpu,'static void flip_page(')
assert flip.index('pl_swapchain_submit_frame(') < flip.index('mp_hw_output_commit(')
assert 'submitted && p->hw_output_rendered' in flip and 'mp_hw_output_unclassified' in flip
assert 'actual_surface && actual_surface == g->hw_output_surface_id' in flip
assert 'hw_output_current_or_confirmed' in flip
assert 'if (surface_rc == 0)' in window and 'ctx->surface_id = surface' in window
assert 'event->hardwareFence->load() != event->hardwareRevision' in native
assert 'lastHardwareRevision = evidence.revision;' in native
redispatch=native[native.index('if ((evidence.wire != lastHardwareWire'):native.index('if ((evidence.wire != lastHardwareWire')+300]
redispatch=redispatch[:redispatch.index('DispatchVideoParams();')+len('DispatchVideoParams();')]
# 真实 event loop 四条路径必须共同接入回复身份门禁，禁止 Load 提前激活。
event_loop=extract(native,'    void EventLoop(')
for marker in ['MPV_EVENT_START_FILE && event->data','MPV_EVENT_COMMAND_REPLY) {','MPV_EVENT_END_FILE) {','MPV_EVENT_FILE_LOADED) {']:
    branch=extract(event_loop,'if (event->event_id == '+marker)
    assert 'RefreshHardwareObservation(loadedEntry)' in branch
assert 'hwObservationMediaActive_ = true' not in extract(native,'    NativeResult Load(')
for method in ['    NativeResult Stop(', '    void Release()']:
    body=extract(native,method)
    assert body.index('InvalidateCompletion();') < body.index('ControlHardwareObservation(')
assert (args.mpv/'common/host_hw_output_api.h').read_bytes()==(ROOT/'native/mpv/host_hw_output_api.h').read_bytes()
assert (args.mpv/'common/host_dv_output_api.h').read_bytes()==(ROOT/'native/mpv/host_dv_output_api.h').read_bytes()
assert flip.index('pl_swapchain_submit_frame(') < flip.index('mp_dv_output_commit(') < flip.index('mp_hw_output_commit(')
assert 'p->dv_observation.pending, p->dv_output_range' in flip
assert draw.index('p->dv_output_el_attached = candidate->enhancement_layer != NULL') < draw.index('pl_render_image_mix(')
assert draw.index('target.color.transfer == PL_COLOR_TRC_PQ') < draw.index('pl_render_image_mix(')
assert event_loop.count('ReadPlaybackEvidence(player)') == 2
c=r"""
#include <assert.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdio.h>
#include "common/hw-output-state.h"
#include "common/host_hw_output_api.h"
#include "common/dv-output-state.h"
#define MPV_ERROR_INVALID_PARAMETER -4
typedef pthread_mutex_t mp_mutex;
#define mp_mutex_lock pthread_mutex_lock
#define mp_mutex_unlock pthread_mutex_unlock
struct mpv_global { atomic_ullong host_session_id; mp_mutex hw_output_lock;
 struct mp_hw_output_state hw_output; struct mp_dv_output_state dv_output; unsigned hw_output_suspend; uint64_t hw_output_surface_id; };
struct MPContext {struct mpv_global*global;};
typedef struct mpv_handle {struct MPContext*mpctx;} mpv_handle;
struct vo_ohos_state {void* native_window;uint64_t surface_id;};
struct vo {struct mpv_global*global;struct vo_ohos_state*ohos;};
API
int main(void) {
 struct mpv_global g={.hw_output_lock=PTHREAD_MUTEX_INITIALIZER};
 struct MPContext core={&g};mpv_handle h={&core};struct vo_ohos_state target={(void*)1,111};struct vo vo={&g,&target};
 assert(vo_ohos_surface_id(&vo)==111);target.native_window=NULL;assert(!vo_ohos_surface_id(&vo));target.native_window=(void*)1;
 mpv_host_hw_output_record s={.size=sizeof(s),.abi_version=MPV_HOST_HW_OUTPUT_ABI_VERSION};
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_ATTACH,17,0,1,111)==0);
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_LOAD,17,1,1,0)==0);
 assert(mpv_host_hw_output_snapshot_v1(&h,&s)==0&&s.state==MPV_HOST_HW_PENDING);
 assert(g.hw_output_surface_id==111 && mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_ATTACH,17,1,1,222)<0);
 struct mp_hw_output_token t=mp_hw_output_admit(&g.hw_output,17,1);
 unsigned e=MP_HW_OUTPUT_NONEMPTY_SINGLE|MP_HW_OUTPUT_RENDERED|MP_HW_OUTPUT_SUBMITTED|MP_HW_OUTPUT_OHCODEC_ACQUIRED;
 assert(mp_hw_output_commit(&g.hw_output,t,e));
 assert(hw_output_current_or_confirmed(&g.hw_output,t)); // failed same-frame redraw invalidates
 assert(mpv_host_hw_output_snapshot_v1(&h,&s)==0&&s.state==MPV_HOST_HW_HARDWARE&&s.session_id==17&&s.load_generation==1&&s.surface_generation==1);
 struct mp_hw_output_token old=mp_hw_output_admit(&g.hw_output,17,1);
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_SEEK,17,1,1,0)==0);
 assert(g.hw_output_suspend==1 && !mp_hw_output_commit(&g.hw_output,old,e));
 assert(!hw_output_current_or_confirmed(&g.hw_output,t)); // stale prior epoch rejects
 assert(mpv_host_hw_output_snapshot_v1(&h,&s)==0&&s.state==MPV_HOST_HW_UNKNOWN);
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_ATTACH,17,1,1,111)==0&&g.hw_output_suspend==1); // idempotent bind cannot resume
 vo_hw_output_invalidate(&vo,true);
 assert(g.hw_output_suspend==0);
 t=mp_hw_output_admit(&g.hw_output,17,1);assert(mp_hw_output_commit(&g.hw_output,t,e));
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_DETACH,17,1,1,0)==0);
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_ATTACH,17,1,1,111)<0); // stale Surface
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_ATTACH,17,1,2,222)==0);
 assert(mpv_host_hw_output_snapshot_v1(&h,&s)==0&&s.surface_generation==2&&s.state==MPV_HOST_HW_PENDING);
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_LOAD,17,2,2,0)==0);
 assert(!mp_hw_output_admit(&g.hw_output,17,1).admission_serial); // old media
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_STOP,17,2,2,0)==0);
 vo_hw_output_invalidate(&vo,true);assert(g.hw_output_suspend==2); // seek reset cannot resume stop
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_LOAD,17,3,2,0)==0);
 assert(mpv_host_hw_output_control_v1(&h,MPV_HOST_HW_CLOSE,17,3,2,0)==0);
 assert(mpv_host_hw_output_snapshot_v1(&h,&s)==0&&s.state==MPV_HOST_HW_UNKNOWN);
 s.abi_version=0;assert(mpv_host_hw_output_snapshot_v1(&h,&s)<0);
 // 模拟 VO 请求的连续单帧与双帧 lookahead：真实 stamp 与候选门禁，
 // 实际 commit 始终须以当前 admission，而非预排队较旧 serial。
 for (unsigned depth=1;depth<=2;depth++) {
  struct mp_hw_output_state q={0};
  assert(mp_hw_output_bind(&q,17,1,1,true));
  struct mp_hw_output_token current=mp_hw_output_admit(&q,17,1);
  struct mp_hw_output_token queued10=mp_hw_output_queue_stamp(current,17,1);
  struct mp_hw_output_token queued11={0};
  if(depth==2) queued11=mp_hw_output_queue_stamp(current,17,1);
  assert(mp_hw_output_queued_current(queued10,current,10,10,17,1));
  assert(mp_hw_output_commit(&q,current,e));
  struct mp_hw_output_token next=mp_hw_output_admit(&q,17,1);
  if(depth==1) queued11=mp_hw_output_queue_stamp(next,17,1);
  assert(mp_hw_output_queued_current(queued11,next,11,11,17,1));
  assert(!mp_hw_output_queued_current(queued11,next,11,12,17,1));
  assert(!mp_hw_output_queued_current(queued11,next,11,11,17,2));
  assert(!mp_hw_output_queued_current(queued11,next,11,11,18,1));
  assert(!mp_hw_output_queued_current((struct mp_hw_output_token){0},next,11,11,17,1));
  assert(!mp_hw_output_queue_stamp(current,17,2).admission_serial);
  assert(!mp_hw_output_queued_current(next,current,11,11,17,1));
  assert(mp_hw_output_commit(&q,next,e)&&q.state==MP_HW_OUTPUT_HARDWARE);
  assert(hw_output_current_or_confirmed(&q,next)); // same-frame failed redraw invalidation
  assert(mp_hw_output_invalidate(&q));
  struct mp_hw_output_token after_seek=mp_hw_output_admit(&q,17,1);
  assert(!mp_hw_output_queued_current(queued11,after_seek,11,11,17,1));
  assert(mp_hw_output_bind(&q,17,1,2,true));
  struct mp_hw_output_token after_surface=mp_hw_output_admit(&q,17,1);
  assert(!mp_hw_output_queued_current(queued11,after_surface,11,11,17,1));
  assert(mp_hw_output_bind(&q,17,2,2,true));
  struct mp_hw_output_token after_load=mp_hw_output_admit(&q,17,2);
  assert(!mp_hw_output_queued_current(queued11,after_load,11,11,17,2));
 }
 // Actual committed DV state: positive renderer dispatch, never source metadata.
 struct mpv_global gd={.hw_output_lock=PTHREAD_MUTEX_INITIALIZER};struct MPContext cd={&gd};mpv_handle hd={&cd};
 assert(mpv_host_hw_output_control_v1(&hd,MPV_HOST_HW_ATTACH,17,0,1,111)==0);
 assert(mpv_host_hw_output_control_v1(&hd,MPV_HOST_HW_LOAD,17,1,1,0)==0);
 mpv_host_dv_output_record dv={.size=sizeof(dv),.abi_version=MPV_HOST_DV_OUTPUT_ABI_VERSION};
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && !dv.submit_serial);
 struct mp_hw_output_token dt=mp_hw_output_admit(&gd.hw_output,17,1);
 mp_dv_output_commit(&gd.dv_output,&gd.hw_output,dt,true,true,false,MP_DV_RESHAPE|MP_DV_FEL,MPV_HOST_DV_RANGE_HDR10);
 assert(mp_hw_output_unclassified(&gd.hw_output,dt)); // DV independent of HW confirmation
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && dv.flags==(MPV_HOST_DV_RPU_APPLIED|MPV_HOST_DV_EL_ATTACHED|MPV_HOST_DV_FEL_APPLIED) && dv.output_range==MPV_HOST_DV_RANGE_HDR10 && dv.load_generation==1);
 struct mp_hw_output_token next_dv=mp_hw_output_admit(&gd.hw_output,17,1);
 mp_dv_output_commit(&gd.dv_output,&gd.hw_output,next_dv,true,true,true,MP_DV_RESHAPE,MPV_HOST_DV_RANGE_HDR10);
 assert(mp_hw_output_commit(&gd.hw_output,next_dv,e));
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && dv.flags==(MPV_HOST_DV_RPU_APPLIED|MPV_HOST_DV_EL_ATTACHED|MPV_HOST_DV_EL_RESIDUAL_INACTIVE));
 // Same-frame cache redraw cannot replace proof and stale earlier token cannot resurrect it.
 mp_dv_output_commit(&gd.dv_output,&gd.hw_output,dt,true,true,false,MP_DV_RESHAPE|MP_DV_FEL,MPV_HOST_DV_RANGE_HDR10);
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && !(dv.flags&MPV_HOST_DV_FEL_APPLIED));
 next_dv=mp_hw_output_admit(&gd.hw_output,17,1);
 mp_dv_output_commit(&gd.dv_output,&gd.hw_output,next_dv,false,true,false,MP_DV_RESHAPE|MP_DV_FEL,MPV_HOST_DV_RANGE_HDR10);
 assert(mp_hw_output_unclassified(&gd.hw_output,next_dv));
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && !dv.flags && !dv.output_range);
 assert(mpv_host_hw_output_control_v1(&hd,MPV_HOST_HW_SEEK,17,1,1,0)==0);
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && !dv.submit_serial);
 assert(mpv_host_hw_output_control_v1(&hd,MPV_HOST_HW_DETACH,17,1,1,0)==0);
 assert(mpv_host_hw_output_control_v1(&hd,MPV_HOST_HW_ATTACH,17,1,2,222)==0);
 assert(mpv_host_hw_output_control_v1(&hd,MPV_HOST_HW_LOAD,17,2,2,0)==0);
 mp_dv_output_commit(&gd.dv_output,&gd.hw_output,next_dv,true,true,false,MP_DV_RESHAPE|MP_DV_FEL,MPV_HOST_DV_RANGE_HDR10);
 assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)==0 && !dv.submit_serial);
 dv.abi_version=0;assert(mpv_host_dv_output_snapshot_v1(&hd,&dv)<0);
 puts("PASS actual DV submit state: flags/range, stale media and seek/surface, unknown and cache");
 puts("PASS actual producer prequeue 1/2 frame progression, current commit, stale epoch/media/surface/redraw rejection");
 puts("PASS actual producer control/snapshot and seek reset source with epoch doubles");
}
""".replace('API',extract(producer,'int mpv_host_hw_output_control_v1(')+'\n'+extract(producer,'int mpv_host_hw_output_snapshot_v1(')+'\n'+extract(producer,'int mpv_host_dv_output_snapshot_v1(')+'\n'+extract(vo,'static void vo_hw_output_invalidate(')+'\n'+extract(gpu,'static bool hw_output_current_or_confirmed(')+'\n'+extract(window,'uint64_t vo_ohos_surface_id('))
cpp=r"""
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <cstring>
#include <cassert>
#include <iostream>
#include <mutex>
#include <vector>
#include <mpv/client.h>
#include "host_hw_output_api.h"
#include "host_dv_output_api.h"
struct mpv_handle{};
namespace vidall::render { enum class RenderBackend {Vulkan,Software}; }
mpv_host_hw_output_record record{};
mpv_host_dv_output_record dvrecord{};
bool dv_snapshot_ok=true;
bool control_ok=true,snapshot_ok=true;
int control(mpv_handle*,uint32_t,uint64_t,uint64_t,uint64_t,uint64_t){return control_ok?0:-1;}
int snapshot(mpv_handle*,mpv_host_hw_output_record*out){if(!snapshot_ok)return -1;*out=record;return 0;}
int dvsnapshot(mpv_handle*,mpv_host_dv_output_record*out){if(!dv_snapshot_ok)return -1;*out=dvrecord;return 0;}
namespace vidall::runtime {
void* ResolveMpvSymbol(const char* n){if(!strcmp(n,"mpv_host_hw_output_control_v1"))return reinterpret_cast<void*>(control);if(!strcmp(n,"mpv_host_dv_output_snapshot_v1"))return reinterpret_cast<void*>(dvsnapshot);return reinterpret_cast<void*>(snapshot);}
}
struct Harness {
 std::shared_ptr<mpv_handle> player_=std::make_shared<mpv_handle>();
 std::shared_ptr<std::atomic<uint64_t>> hwEvidenceFence_=std::make_shared<std::atomic<uint64_t>>(2);
 std::atomic<uint64_t> eventEpoch_{3},generation_{4},surfaceSessionHandle_{9};
 std::atomic<bool> hwObservationFaulted_{false},positionActive_{true},hwObservationMediaActive_{true},released_{false},hwPolicyDisabled_{false},hwPolicyKnown_{true};
 vidall::render::RenderBackend renderBackend_=vidall::render::RenderBackend::Vulkan;
 std::mutex completionMutex_;
 uint64_t completionEpoch_=3,eventSequence_=0;
 int64_t completionEntry_=10;
 bool completionReplied_=true;
 bool completionWebDavTrust_=false;std::atomic<bool> webDavTrustRestricted_{false};
 std::vector<mpv_event_end_file> completionEnded_;
 // 仅替代回调投递，保留真实完成逻辑的 epoch 关闭契约。
 void DispatchCompletion(int){completionEpoch_=0;}
 void reply(uint64_t id,int64_t entry,int error=0){
  char key[]="playlist_entry_id";char* keys[]={key};
  mpv_node value{};value.format=MPV_FORMAT_INT64;value.u.int64=entry;
  mpv_node_list list{};list.num=1;list.keys=keys;list.values=&value;
  mpv_event_command command{};command.result.format=MPV_FORMAT_NODE_MAP;command.result.u.list=&list;
  mpv_event event{};event.reply_userdata=id;event.error=error;event.data=&command;
  CompletionReply(event);
 }
 void end(int64_t entry){mpv_event_end_file event{};event.playlist_entry_id=entry;event.reason=MPV_END_FILE_REASON_EOF;CompleteFile(&event);}
 bool known(const char* s){return ReadHardwareEvidence(player_.get()).wire==s;}
 std::string playback(){return ReadPlaybackEvidence(player_.get()).wire;}
 METHODS
};
int main(){
 // 编译真实 polling 分支：同 wire 的 revision 变化也须重新投递。
 std::string lastHardwareWire="policy-disabled";uint64_t lastHardwareRevision=2;
 int videoWidth_=1920,videoHeight_=1080,calls=0;
 auto DispatchVideoParams=[&]{calls++;};
 Harness::HardwareEvidence evidence{"policy-disabled",2};
 auto poll=[&]{REDISPATCH};
 poll();assert(calls==0);evidence.revision=4;poll();assert(calls==1);
 lastHardwareRevision=4;evidence.wire="unknown";poll();assert(calls==2);
 videoWidth_=0;evidence.revision=6;poll();assert(calls==2);
 Harness h;
 record={sizeof(record),MPV_HOST_HW_OUTPUT_ABI_VERSION,9,3,4,7,1,MPV_HOST_HW_HARDWARE,0};
 assert(h.known("|hw1|hardware|3|4|7"));
 dvrecord={sizeof(dvrecord),MPV_HOST_DV_OUTPUT_ABI_VERSION,9,3,4,7,1,MPV_HOST_DV_RPU_APPLIED|MPV_HOST_DV_EL_ATTACHED|MPV_HOST_DV_FEL_APPLIED,MPV_HOST_DV_RANGE_HDR10};
 assert(h.playback()=="|dv1|||1|1|FEL|1|HDR10|hw1|hardware|3|4|7");
 // VO can invalidate its observation epoch between the two ABI queries, without changing the host fence.
 dvrecord.observation_epoch=8;assert(h.playback()=="|hw1|unknown|0|0|0");
 record.observation_epoch=8;dvrecord.observation_epoch=7;assert(h.playback()=="|hw1|unknown|0|0|0");
 dvrecord.observation_epoch=8;assert(h.playback()=="|dv1|||1|1|FEL|1|HDR10|hw1|hardware|3|4|8");
 record.state=MPV_HOST_HW_PENDING;assert(h.playback()=="|dv1|||1|1|FEL|1|HDR10|hw1|unknown|0|0|0");
 h.hwPolicyDisabled_=true;assert(h.playback()=="|dv1|||1|1|FEL|1|HDR10|hw1|policy-disabled|3|4|0");h.hwPolicyDisabled_=false;
 record.state=MPV_HOST_HW_HARDWARE;record.observation_epoch=7;dvrecord.observation_epoch=7;
 dvrecord.load_generation=2;assert(h.playback()=="|hw1|hardware|3|4|7");dvrecord.load_generation=3;
 dvrecord.flags=MPV_HOST_DV_FEL_APPLIED;assert(h.playback()=="|hw1|hardware|3|4|7");
 dvrecord.flags=MPV_HOST_DV_RPU_APPLIED|MPV_HOST_DV_EL_ATTACHED|MPV_HOST_DV_EL_RESIDUAL_INACTIVE;
 assert(h.playback()=="|dv1|||1|1||0|HDR10|hw1|hardware|3|4|7");
 dv_snapshot_ok=false;assert(h.playback()=="|hw1|hardware|3|4|7");dv_snapshot_ok=true;
 record.state=MPV_HOST_HW_SOFTWARE;assert(h.known("|hw1|software|3|4|7"));
 record.surface_generation=5;assert(h.known("|hw1|unknown|0|0|0"));
 record.surface_generation=4;record.load_generation=2;assert(h.known("|hw1|unknown|0|0|0"));
 record.load_generation=3;record.session_id=8;assert(h.known("|hw1|unknown|0|0|0"));
 record.session_id=9;record.submit_serial=0;assert(h.known("|hw1|unknown|0|0|0"));
 record.submit_serial=1;record.state=MPV_HOST_HW_PENDING;assert(h.known("|hw1|unknown|0|0|0"));
 record.state=MPV_HOST_HW_HARDWARE;h.hwEvidenceFence_->fetch_add(1);assert(h.known("|hw1|unknown|0|0|0"));h.hwEvidenceFence_->fetch_add(1);
 h.positionActive_=false;assert(h.known("|hw1|unknown|0|0|0"));h.positionActive_=true;
 h.hwPolicyDisabled_=true;assert(h.known("|hw1|policy-disabled|3|4|0"));h.hwPolicyDisabled_=false;
 // 锁定真实命令回复关联，重载旧 END_FILE 不得屏蔽新媒体，也不能凭 FILE_LOADED 就声称硬件输出。
 assert(h.BeginCompletion(4)==4);
 h.hwObservationMediaActive_=false; // 真正 Load() 的提交前清理。
 h.end(10);h.RefreshHardwareObservation(-1);
 h.RefreshHardwareObservation(20); // FILE_LOADED 先于新命令回复
 assert(!h.hwObservationMediaActive_&&h.known("|hw1|unknown|0|0|0"));
 h.reply(3,10);h.RefreshHardwareObservation(20); // stale reply
 assert(!h.hwObservationMediaActive_);
 h.reply(4,20);h.RefreshHardwareObservation(20);
 assert(h.hwObservationMediaActive_&&h.known("|hw1|unknown|0|0|0")); // 旧 load3 提交仍不匹配
 record.load_generation=4;record.state=MPV_HOST_HW_PENDING;
 assert(h.known("|hw1|unknown|0|0|0"));
 record.state=MPV_HOST_HW_HARDWARE;
 assert(h.known("|hw1|hardware|4|4|7"));
 auto re0=h.hwEvidenceFence_->load();
 h.end(10);h.RefreshHardwareObservation(20); // late END_FILE from replaced file
 assert(h.hwEvidenceFence_->load()==re0&&h.known("|hw1|hardware|4|4|7"));
 h.end(20);h.RefreshHardwareObservation(-1);
 assert(!h.hwObservationMediaActive_&&h.hwEvidenceFence_->load()==re0+2);
 assert(h.known("|hw1|unknown|0|0|0"));
 assert(h.BeginCompletion(5)==5);h.reply(5,30);h.RefreshHardwareObservation(-1); // reply first
 assert(!h.hwObservationMediaActive_);
 h.RefreshHardwareObservation(30);assert(h.hwObservationMediaActive_);
 record.load_generation=5;assert(h.known("|hw1|hardware|5|4|7"));
 h.InvalidateCompletion();h.RefreshHardwareObservation(30); // stop/close, late load signal
 assert(!h.hwObservationMediaActive_&&h.known("|hw1|unknown|0|0|0"));
 assert(h.BeginCompletion(6)==6);h.end(40);h.reply(6,40);h.RefreshHardwareObservation(40); // end before reply
 assert(!h.hwObservationMediaActive_&&h.known("|hw1|unknown|0|0|0"));
 assert(h.BeginCompletion(7)==7);h.reply(7,50,-1);h.RefreshHardwareObservation(50); // rejected load
 assert(!h.hwObservationMediaActive_);
 // 正常取样仍要求真正同一 load 的已提交帧。
 assert(h.BeginCompletion(8)==8);h.reply(8,60);h.RefreshHardwareObservation(60);
 record.load_generation=8;assert(h.known("|hw1|hardware|8|4|7"));
 control_ok=false;auto re=h.hwEvidenceFence_->load();assert(!h.ControlHardwareObservation(MPV_HOST_HW_SEEK,9,8,4));
 assert(h.hwEvidenceFence_->load()==re+2 && h.known("|hw1|unknown|0|0|0"));
 std::cout<<"PASS actual HAR evidence read/control source with tuple and revision doubles\n";
}
""".replace('REDISPATCH',redispatch).replace('METHODS','\n'.join(extract(native, marker) for marker in ['    std::uint64_t BeginCompletion(','    void InvalidateCompletion(', '    void CompletionReply(', '    void CompleteFile(', '    void RefreshHardwareObservation(', '    bool ControlHardwareObservation('])+'\n'+extract(native,'    struct HardwareEvidence')+';\n'+extract(native,'    HardwareEvidence ReadHardwareEvidence(')+'\n'+extract(native,'    HardwareEvidence ReadPlaybackEvidence('))
parser=(ROOT/'packages/vidall-player/src/main/ets/internal/hardwareOutputObservation.ets').read_text()
dv_parser=(ROOT/'packages/vidall-player/src/main/ets/internal/dolbyVisionObservation.ets').read_text().split('\n',1)[1]
ts=parser+'\ninterface DolbyVisionObservation {profile?:number;baseLayerCompatibilityId?:number;rpuApplied?:boolean;enhancementLayerPresent?:boolean;enhancementLayerType?:\"MEL\"|\"FEL\";enhancementLayerApplied?:boolean;outputDynamicRange?:\"SDR\"|\"HDR10\"|\"HLG\"|\"unknown\";}\n'+dv_parser+r"""
import assert from 'node:assert/strict';
const old=Array(15).fill('');old[1]='ohcodec';old[14]='vulkan';
assert.equal(parseHardwareOutputObservation(old,3,4),undefined);
const wire=(...x:string[])=>[...old,'hw1',...x];
assert.equal(parseHardwareOutputObservation(wire('hardware','3','4','7'),3,4),'active');
assert.equal(parseHardwareOutputObservation(wire('software','3','4','7'),3,4),'fallback');
assert.equal(parseHardwareOutputObservation(wire('policy-disabled','3','4','0'),3,4),'unavailable');
assert.equal(parseHardwareOutputObservation(wire('hardware','2','4','7'),3,4),undefined);
assert.equal(parseHardwareOutputObservation(wire('hardware','3','5','7'),3,4),undefined);
assert.equal(parseHardwareOutputObservation(wire('hardware','3','4','0'),3,4),undefined);
assert.equal(parseHardwareOutputObservation(wire('unknown','3','4','7'),3,4),undefined);
assert.deepEqual(stripHardwareOutputSuffix(wire('hardware','3','4','7')),old);
const dv=[...old,'dv1','5','0','1','0','unknown','0','HDR10'];
assert.deepEqual(stripHardwareOutputSuffix([...dv,'hw1','hardware','3','4','7']),dv);
const committed=[...old,'dv1','','','1','1','FEL','1','HDR10'];
assert.deepEqual(parseDolbyVisionObservation(committed,'vulkan'),{rpuApplied:true,enhancementLayerPresent:true,enhancementLayerType:'FEL',enhancementLayerApplied:true,outputDynamicRange:'HDR10'});
assert.equal(parseDolbyVisionObservation([...old,'dv1','5','','1','1','FEL','1','HDR10'],'vulkan'),undefined);
assert.equal(parseDolbyVisionObservation(committed,'opengles'),undefined);
assert.equal(parseDolbyVisionObservation([...old,'dv1','','','1','1','FEL','1','DOLBY_VISION'],'vulkan'),undefined);
console.log('PASS actual hardware wire parser with legacy and stale tuple, preserves dv1');
"""
with tempfile.TemporaryDirectory() as td:
    p=Path(td);(p/'producer.c').write_text(c);(p/'har.cpp').write_text(cpp);(p/'wire.ts').write_text(ts)
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-pthread','-I'+str(args.mpv),str(p/'producer.c'),'-o',str(p/'producer')],check=True)
    subprocess.run([str(p/'producer')],check=True)
    subprocess.run(['c++','-std=c++17','-Wall','-Wextra','-Werror','-pthread','-I'+str(ROOT/'release/inputs/004-normal-core/include'),'-I'+str(ROOT/'native/mpv'),str(p/'har.cpp'),'-o',str(p/'har')],check=True)
    subprocess.run([str(p/'har')],check=True)
    subprocess.run(['node','--experimental-strip-types',str(p/'wire.ts')],check=True)
