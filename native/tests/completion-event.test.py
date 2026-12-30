#!/usr/bin/env python3
"""编译实际 NAPI 类的 completion 方法；仅替换 NAPI 投递，覆盖媒体身份交错。"""
import pathlib,subprocess,tempfile,os,re,sys
ROOT=pathlib.Path(__file__).resolve().parents[2]
source=pathlib.Path(os.environ.get('NATIVE_COMPLETION_SOURCE',ROOT/'packages/vidall-player/src/main/cpp/napi_init.cpp')).read_text()
def method(name):
    at=source.index('    '+name);start=source.index('{',at);depth=1;i=start+1
    while depth:
        depth+=(source[i]=='{')-(source[i]=='}');i+=1
    return source[at:i]
names=['std::uint64_t BeginCompletion(', 'void InvalidateCompletion()', 'void CompletionReply(', 'void CompleteFile(', 'void DispatchCompletion(' ,'void RefreshHardwareObservation(']
legacy='--legacy-red' in sys.argv
methods='' if legacy else '\n'.join(method(n) for n in names)
start=source.index('            if (event->event_id == MPV_EVENT_END_FILE) {');begin=source.index('{',start);depth=1;i=begin+1
while depth:depth+=(source[i]=='{')-(source[i]=='}');i+=1
end_block=source[start:i]
fields=sorted(set(re.findall(r'\b([A-Za-z]\w*_)\s*(?:=|\.clear)',end_block)))
fields=[f for f in fields if f not in ['completionEpoch_','eventEpoch_','generation_','released_','hwObservationMediaActive_']]
extras='struct Field {void clear(){};template<class T> Field& operator=(T){return *this;}};'+''.join('Field '+f+';' for f in fields)
load='struct NativeResult {bool ok;uint64_t handle;const char* error;};' + method('NativeResult Load(')
load+=' NativeResult load(){return Load("same://input", "", "", "", 1);}'
reply_line=''
if not legacy:
    reply_line=method('if (event->event_id == MPV_EVENT_COMMAND_REPLY) {')
    assert 'CompletionReply(*event);' in reply_line and 'RefreshHardwareObservation(loadedEntry);' in reply_line
    stop=method('NativeResult Stop(')
    add_external=method('NativeResult AddExternalTrack(')
    release=method('void Release()')
    assert stop.index('InvalidateCompletion();') < stop.index('mpv_command_async(')
    assert release.index('InvalidateCompletion();') < release.index('released_ = true;') < release.index('eventThread_.join()')


code=r'''
#include "session_isolation.h"
#include "environment_lifetime.h"
#include "webdav_https_trust.h"
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <vector>
#include <algorithm>
#include <string>
#include <cstring>
#include <cassert>
#include <thread>
#include <future>
#include <functional>
#include <condition_variable>
#include <chrono>
struct mpv_handle;
struct Handle {mpv_handle* get(){return nullptr;}};
struct Event {std::string type,message;uint64_t epoch,sequence,generation;std::shared_ptr<vidall::runtime::SessionIsolation> isolation;std::shared_ptr<std::atomic<bool>> callbackOpen;uint64_t runtimeGeneration;bool compatible;std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment;};
static constexpr int napi_tsfn_nonblocking=0,napi_ok=0;
static bool legacyCore=std::getenv("VIDALL_TEST_LEGACY_LOAD")!=nullptr;
static uint64_t requested=0,boundSession=0;static int submitResult=0,hostCalls=0;
static std::function<void()> onSubmit;
static std::string submittedUri;static std::vector<std::string> submittedArgs;
namespace vidall::network { bool fileApproved=true, backendApproved=true, demuxApproved=true, ignoreApproved=true;
bool verifiedCertificateFile(const std::string&,const std::string&,const std::string&){return fileApproved;}
bool supportsVerifiedWebDavTls(){return backendApproved;}
bool supportsScopedWebDavIgnore(){return ignoreApproved;}
bool supportsWebDavDemuxer(WebDavDirectFormat format){return demuxApproved&&format!=WebDavDirectFormat::None;} }
// Completion 测试不连接 NAS；Registry 本身另由 smb-stream/run.sh 验证。
namespace vidall::smb {
static bool IsSmbUri(const std::string& uri){return uri.compare(0,6,"smb://")==0;}
struct TicketStub {
 bool active=false;
 std::string Stage(const std::string&,const std::string&,const std::string&){active=true;return "vidallsmb://1";}
 void Revoke(){active=false;}
};
}

#define mpv_command_async test_command_async
#include <mpv/client.h>
extern "C" int test_command_async(mpv_handle*,uint64_t userdata,const char**args){requested=userdata;submittedUri=args[1]?args[1]:"";submittedArgs.clear();for(size_t i=0;args[i];++i)submittedArgs.emplace_back(args[i]);if(onSubmit)onSubmit();return submitResult;}
#define RTLD_DEFAULT nullptr
static int host_load(mpv_handle*p,uint64_t generation,uint64_t session,const char**args){boundSession=session;hostCalls++;return test_command_async(p,generation,args);}
namespace vidall::runtime { static void* ResolveMpvSymbol(const char*name){assert(!strcmp(name,"mpv_host_loadfile_async"));return legacyCore?nullptr:reinterpret_cast<void*>(host_load);} }
namespace vidall { namespace runtime { std::atomic<bool> terminal{false};const char* AdmissionError(){return terminal?"terminal":nullptr;} } }
class Harness {
public:
uint64_t runtimeGeneration_=1;bool compatible_=false;
std::shared_ptr<vidall::runtime::EnvironmentLifetime> environment_;
const char* RuntimeAdmissionError(){return vidall::runtime::AdmissionError();}
std::shared_ptr<vidall::runtime::SessionIsolation> isolation_;
std::shared_ptr<std::atomic<bool>> callbackOpen_;
std::mutex completionMutex_,callbackMutex_,lifecycleMutex_;void* eventTsfn_=this;bool rendererReady_=true;std::atomic<uint64_t> eventEpoch_{0},generation_{1},eventSequence_{0};std::atomic<bool> released_{false};
uint64_t completionEpoch_=0,completionGeneration_=0;int64_t completionEntry_=-1;bool completionReplied_=false;std::vector<mpv_event_end_file> completionEnded_;bool mpvInitialized_=true;int64_t activeEntry=-1,loadedEntry=-1;
static std::string EscapeMpvOptionValue(const std::string& input){return input;}
vidall::smb::TicketStub smb_;
int mpv_set_option_string(void*,const char*,const char*){return 0;}
Handle player_;bool diagnosticsStopped_=false,firstFrameSent_=false; EXTRAS
std::atomic<bool> hwObservationMediaActive_{false};
bool hwObservationBound_=false;
bool completionWebDavTrust_=false;std::atomic<bool> webDavTrustRestricted_{false};
std::shared_ptr<std::atomic<uint64_t>> hwEvidenceFence_=std::make_shared<std::atomic<uint64_t>>(2);
enum {MPV_HOST_HW_LOAD=3,MPV_HOST_HW_STOP=5};
bool ControlHardwareObservation(unsigned,uint64_t,uint64_t,uint64_t){return true;}
std::vector<uint64_t> errors;std::vector<std::pair<uint64_t,uint64_t>> sent;std::mutex testMutex;std::condition_variable cv;bool block=false,entered=false,unblock=false;
bool verifyOrder=false;std::atomic<bool> preparing{false};
void Dispatch(const std::string& type,const std::string& message){if(type=="state"&&message=="preparing")preparing=true;if(type=="error")errors.push_back(eventEpoch_); if(type=="state"&&message=="completed")sent.push_back({eventEpoch_,generation_});}
LOAD
@@STOP@@
@@ADD_EXTERNAL@@
void process(mpv_event* event){do { @@REPLY@@ @@END_BLOCK@@ } while(false);}

void QueueEventLocked(const std::string&type,const std::string&message,uint64_t epoch){
 auto* event=new Event{type,message,epoch,++eventSequence_,generation_.load(),isolation_,callbackOpen_,runtimeGeneration_,compatible_,environment_};
 napi_call_threadsafe_function(eventTsfn_,event,napi_tsfn_nonblocking);
}
int napi_call_threadsafe_function(void*,Event* event,int){std::unique_lock<std::mutex> lk(testMutex);if(block){entered=true;cv.notify_all();cv.wait(lk,[&]{return unblock;});}if(verifyOrder)assert(preparing);if(event->message=="completed")sent.push_back({event->epoch,event->generation});else errors.push_back(event->epoch);delete event;return napi_ok;}
METHODS
void reply(uint64_t request,int64_t id,int error=0){mpv_node value{};value.format=MPV_FORMAT_INT64;value.u.int64=id;char key[]="playlist_entry_id";char* keys[]={key};mpv_node_list list{1,&value,keys};mpv_event_command command{};command.result.format=MPV_FORMAT_NODE_MAP;command.result.u.list=&list;mpv_event event{};event.event_id=MPV_EVENT_COMMAND_REPLY;event.reply_userdata=request;event.error=error;event.data=&command;process(&event);}
void end(int64_t id,int reason=MPV_END_FILE_REASON_EOF){mpv_event_end_file end{};end.reason=static_cast<mpv_end_file_reason>(reason);end.playlist_entry_id=id;mpv_event event{};event.event_id=MPV_EVENT_END_FILE;event.data=&end;process(&event);}
};
int main(){
 {Harness h;h.load();assert(legacyCore?hostCalls==0:(boundSession==1&&hostCalls==1));assert(requested==h.eventEpoch_&&requested>0);h.reply(requested,10);h.end(10);assert(h.sent.size()==1);}
 {Harness h;h.verifyOrder=true;std::future<void> processing;std::promise<void> entered;
  onSubmit=[&]{auto request=requested;
   processing=std::async(std::launch::async,[&,request]{entered.set_value();h.reply(request,10);h.end(10);});
   entered.get_future().wait();
   assert(processing.wait_for(std::chrono::milliseconds(30))==std::future_status::timeout);
  };
  assert(h.load().ok);processing.get();onSubmit={};assert(h.sent.size()==1);
 }
 {Harness h;h.rendererReady_=false;assert(!h.load().ok);h.rendererReady_=true;assert(h.load().ok);h.reply(requested,10);h.end(10);assert(h.sent.size()==1&&h.sent[0].first==2);}
 {Harness h;submitResult=-1;h.load();submitResult=0;h.reply(requested,10);h.end(10);assert(h.sent.empty());}
 {Harness h;assert(h.Load("smb://host/share/video.mkv","","","",1).ok);
  assert(submittedUri=="vidallsmb://1"&&h.smb_.active);const auto e=requested;
  h.reply(e,10);h.Stop(1);assert(!h.smb_.active);h.end(10);assert(h.sent.empty());
  submitResult=-1;assert(!h.Load("smb://host/share/video.mkv","","","",1).ok);
  assert(!h.smb_.active);submitResult=0;}
 {Harness h;assert(h.Load("same://input","","","",1,3).ok);assert(requested==3&&h.eventEpoch_==3);
  h.reply(3,10);assert(!h.Load("same://input","","","",1,3).ok);assert(h.eventEpoch_==3);h.end(10);assert(h.sent.size()==1);
  assert(!h.Load("same://input","","","",1,2).ok);assert(!h.Load("same://input","","","",1,9007199254740992ULL).ok);
  assert(h.Load("same://input","","","",1,5).ok);assert(requested==5&&h.eventEpoch_==5);}
 {Harness h;
  const std::string sha(64,'a'),der(64,'b'),origin="https://192.168.1.2:5006";
  const std::string uri=origin+"/safe%20name.mkv",pem="/data/storage/el2/base/haps/entry/files/vidall-webdav-trust/"+sha+".pem";
  assert(!h.Load(uri,"","","",1,1,"https://192.168.1.3:5006",pem,sha,der,"UGREEN").ok&&h.eventEpoch_==0);
  vidall::network::fileApproved=false;assert(!h.Load(uri,"","","",1,1,origin,pem,sha,der,"UGREEN").ok&&h.eventEpoch_==0);vidall::network::fileApproved=true;
  vidall::network::backendApproved=false;assert(!h.Load(uri,"","","",1,1,origin,pem,sha,der,"UGREEN").ok&&h.eventEpoch_==0);vidall::network::backendApproved=true;
  vidall::network::demuxApproved=false;assert(!h.Load(origin+"/a.mp4","","","",1,1,origin,pem,sha,der,"UGREEN").ok&&h.eventEpoch_==0);vidall::network::demuxApproved=true;
  assert(h.Load(uri,"Authorization: Basic fixture","","",1,1,origin,pem,sha,der,"UGREEN").ok);
  assert(submittedArgs.size()==5&&submittedArgs[1]=="lavf://"+uri&&submittedArgs[3]=="-1"&&submittedArgs[4].find("tls-verify=yes")!=std::string::npos&&submittedArgs[4].find("max_redirects=0")!=std::string::npos&&submittedArgs[4].find("vidall_peer_cert_sha256="+der)!=std::string::npos&&submittedArgs[4].find("Basic fixture")==std::string::npos);
  assert(h.webDavTrustRestricted_);assert(std::string(h.AddExternalTrack("subtitle","https://outside.test/sub.srt",1).error)=="WEBDAV_TLS_SOURCE_RESTRICTED");h.reply(1,10);h.loadedEntry=10;h.RefreshHardwareObservation(h.loadedEntry);assert(h.webDavTrustRestricted_);
  assert(h.Load("https://public.example/test.mkv","","","",1,2).ok);
  assert(submittedArgs.size()==3&&h.webDavTrustRestricted_); // 旧受限媒体仍可能播放
  assert(std::string(h.AddExternalTrack("subtitle","https://public.example/sub.srt",1).error)=="WEBDAV_TLS_SOURCE_PENDING");
  assert(submittedArgs[0]=="loadfile");
  h.reply(2,11);h.RefreshHardwareObservation(10);assert(h.webDavTrustRestricted_); // 旧 loaded 不能解除
  h.loadedEntry=11;h.RefreshHardwareObservation(11);assert(!h.webDavTrustRestricted_);
  assert(h.AddExternalTrack("subtitle","https://public.example/sub.srt",1).ok&&submittedArgs[0]=="sub-add");
  submitResult=-1;assert(!h.Load(uri,"","","",1,3,origin,pem,sha,der,"UGREEN").ok&&!h.webDavTrustRestricted_);submitResult=0;
 }
 {Harness h;
  const std::string origin="https://192.168.1.2:5006",uri=origin+"/safe.mp4";
  vidall::network::ignoreApproved=false;
  assert(!h.Load(uri,"","","",1,1,"","","","","","ignore_certificate",origin).ok&&h.eventEpoch_==0);
  vidall::network::ignoreApproved=true;
  assert(!h.Load(uri,"","","",1,1,"invalid-pin","","","","","ignore_certificate",origin).ok&&h.eventEpoch_==0);
  assert(!h.Load(uri,"","","",1,1,"","","","","","ignore_certificate","https://192.168.1.3:5006").ok&&h.eventEpoch_==0);
  assert(!h.Load(uri,"Host: wrong","","",1,1,"","","","","","ignore_certificate",origin).ok&&h.eventEpoch_==0);
  assert(!h.Load(uri,"","smbuser","",1,1,"","","","","","ignore_certificate",origin).ok&&h.eventEpoch_==0);
  assert(h.Load(uri,"Authorization: Basic fixture","","",1,1,"","","","","","ignore_certificate",origin).ok);
  assert(submittedArgs.size()==5&&submittedArgs[1]=="lavf://"+uri&&submittedArgs[4].find("tls-verify=no")!=std::string::npos&&submittedArgs[4].find("vidall_https_ignore_origin="+origin)!=std::string::npos);
  assert(h.webDavTrustRestricted_);
  assert(std::string(h.AddExternalTrack("subtitle","https://outside.test/sub.srt",1).error)=="WEBDAV_TLS_SOURCE_RESTRICTED");
  h.reply(1,10);h.loadedEntry=10;h.RefreshHardwareObservation(10);assert(h.webDavTrustRestricted_);
  assert(h.Load("https://public.example/strict.mkv","","","",1,2).ok);
  assert(submittedArgs.size()==3&&h.webDavTrustRestricted_);
  h.reply(2,11);h.RefreshHardwareObservation(10);assert(h.webDavTrustRestricted_);
  h.loadedEntry=11;h.RefreshHardwareObservation(11);assert(!h.webDavTrustRestricted_);
 }
 {Harness h;auto old=h.BeginCompletion();h.reply(old,10);auto next=h.BeginCompletion();h.reply(next,11);h.end(10,MPV_END_FILE_REASON_ERROR);assert(h.errors.empty());h.end(11,MPV_END_FILE_REASON_ERROR);h.end(11);assert(h.sent.empty()&&h.errors.size()==1&&h.errors[0]==next);}
 {Harness h;auto e=h.BeginCompletion();h.end(10,MPV_END_FILE_REASON_ERROR);h.end(10);h.reply(e,10);assert(h.sent.empty()&&h.errors.size()==1);}
 {Harness h;auto e=h.BeginCompletion();h.end(9);h.reply(e,10);assert(h.sent.empty());h.end(10);assert(h.sent.size()==1);}
 {Harness h;auto e=h.BeginCompletion();h.reply(e,10);h.generation_=0;h.end(10);assert(h.sent.size()==1&&h.sent[0].first==e);}
 {Harness h;auto old=h.BeginCompletion();h.reply(old,10);h.block=true;std::thread eof([&]{h.end(10);});{std::unique_lock<std::mutex> lk(h.testMutex);h.cv.wait(lk,[&]{return h.entered;});}std::atomic<bool> began{false},finished{false};std::thread loading([&]{began=true;h.BeginCompletion();finished=true;});while(!began)std::this_thread::yield();assert(!finished);{std::lock_guard<std::mutex> lk(h.testMutex);h.unblock=true;}h.cv.notify_all();eof.join();loading.join();assert(h.sent.size()==1&&h.sent[0].first==old&&h.eventEpoch_!=old);}

 {Harness h;auto e=h.BeginCompletion();h.reply(e,10);h.end(10);h.end(10);assert(h.sent.size()==1&&h.sent[0].first==e);}
 for(int reason:std::vector<int>{MPV_END_FILE_REASON_STOP,MPV_END_FILE_REASON_QUIT,MPV_END_FILE_REASON_ERROR,MPV_END_FILE_REASON_REDIRECT,99}){Harness h;auto e=h.BeginCompletion();h.reply(e,10);h.end(10,reason);h.end(10);assert(h.sent.empty());}
 {Harness h;auto old=h.BeginCompletion();h.reply(old,10);auto next=h.BeginCompletion();h.reply(old,10);h.reply(next,11);h.end(10);assert(h.sent.empty());h.end(11);assert(h.sent.size()==1&&h.sent[0].first==next);}
 {Harness h;auto e=h.BeginCompletion();h.end(10);h.reply(e,10);h.end(10);assert(h.sent.size()==1);}
 {Harness h;auto e=h.BeginCompletion();h.reply(e,10);h.Stop(1);h.end(10);assert(h.sent.empty());}
 {Harness h;auto old=h.BeginCompletion();h.end(10);auto next=h.BeginCompletion();h.reply(old,10);h.reply(next,11);h.end(11);assert(h.sent.size()==1&&h.sent[0].first==next);}
 {Harness h;auto e=h.BeginCompletion();h.end(10);h.Stop(1);h.reply(e,10);assert(h.sent.empty());}
 for(int mode=0;mode<3;mode++){Harness h;auto e=h.BeginCompletion();h.reply(e,10);if(mode==0)h.InvalidateCompletion();if(mode==1)h.released_=true;if(mode==2)vidall::runtime::terminal=true;h.end(10);assert(h.sent.empty()&&h.errors.empty());vidall::runtime::terminal=false;}
 {Harness h;auto e=h.BeginCompletion();h.reply(e,10);h.generation_=2;h.end(10);assert(h.sent.size()==1&&h.sent[0].second==2);}
 for(int mode=0;mode<6;mode++){Harness h;auto e=h.BeginCompletion();mpv_node values[2]{};for(auto &v:values){v.format=MPV_FORMAT_INT64;v.u.int64=10;}char key[]="playlist_entry_id";char* keys[]={key,key};mpv_node_list list{mode==3?2:1,values,keys};mpv_event_command c{};c.result.format=mode==2?MPV_FORMAT_STRING:MPV_FORMAT_NODE_MAP;c.result.u.list=&list;mpv_event event{};event.reply_userdata=e;event.error=mode==0?-1:0;event.data=mode==1?nullptr:&c;if(mode==4)values[0].format=MPV_FORMAT_DOUBLE;if(mode==5)values[0].u.int64=-1;h.CompletionReply(event);h.reply(e,10);h.end(10);assert(h.sent.empty());}
 {Harness h;auto e=h.BeginCompletion();h.reply(e,10);std::thread t([&]{h.InvalidateCompletion();});t.join();h.end(10);assert(h.sent.empty());}
}
'''.replace('METHODS',methods).replace('EXTRAS',extras).replace('\nLOAD\n','\n'+load+'\n').replace('@@STOP@@',stop if not legacy else '').replace('@@ADD_EXTERNAL@@',add_external if not legacy else '').replace('@@REPLY@@',reply_line).replace('@@END_BLOCK@@',end_block)
if legacy:
    # 原始生产END_FILE分支仅清缓存，不会投递completed；该断言应语义失败。
    before=code[:code.index('int main(){')]
    # baseline没有新增方法，去掉仅用于新实现的load/reply辅助。
    before=before[:before.index('struct NativeResult')]+'void process(mpv_event* event){'+end_block+'} };\n'
    code=before+'int main(){Harness h;mpv_event_end_file end{};end.reason=MPV_END_FILE_REASON_EOF;end.playlist_entry_id=10;mpv_event event{};event.event_id=MPV_EVENT_END_FILE;event.data=&end;h.process(&event);assert(h.sent.size()==1 && "normal EOF must deliver completed");}'
with tempfile.TemporaryDirectory(prefix='completion-contract-') as out:
 p=pathlib.Path(out);(p/'test.cpp').write_text(code)
 subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-pthread','-I'+str(ROOT/'native/runtime'),'-I'+str(ROOT/'release/inputs/004-normal-core/include'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
 if not legacy: subprocess.run([str(p/'test')],check=True,env={**os.environ,'VIDALL_TEST_LEGACY_LOAD':'1'})
print('PASS actual Load/Stop/COMMAND_REPLY/END_FILE/DispatchCompletion (NAPI投递替身), Release源码顺序: EOF唯一、非EOF、reply身份/格式、重载、晚到、失效与线程交错')
