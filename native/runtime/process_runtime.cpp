#include "process_runtime.h"
#if VIDALL_MPV_AVAILABLE
#include <mpv/ohcodec_terminal.h>
#include <dlfcn.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>
#include <cstdlib>
namespace vidall::runtime {
void* ResolveMpvSymbol(const char* name) {
 Dl_info origin{};
 if(dladdr(reinterpret_cast<void*>(&mpv_ohcodec_terminal_api_version), &origin) && origin.dli_fname) {
  void* handle=dlopen(origin.dli_fname,RTLD_NOW|RTLD_NOLOAD);
  if(handle) {
   void* symbol=dlsym(handle,name);
   dlclose(handle); // 链接依赖仍持有映像；只归还本次查找引用。
   return symbol;
  }
 }
#ifndef __OHOS__
 // 宿主测试把核心替身静态链接在可执行文件中，部分系统不能 dlopen 自身。
 return dlsym(RTLD_DEFAULT,name);
#else
 return nullptr;
#endif
}
namespace {
std::atomic<int> state{0};
std::atomic<bool> terminalObserved{false};
std::mutex faultMutex;
FaultHistory faultHistory;
std::uint64_t faultSequence = 0;
void RecordFault(unsigned scope,int error,unsigned stage,std::uint64_t session,std::uint64_t load) {
 std::lock_guard<std::mutex> lock(faultMutex);
 if(faultHistory.count==faultHistory.records.size()) {
  for(unsigned i=1;i<faultHistory.count;i++)faultHistory.records[i-1]=faultHistory.records[i];
  --faultHistory.count;
 }
 if(!session||!load)session=load=0;
 faultHistory.records[faultHistory.count++]={++faultSequence,session,load,error,stage,scope};
}
std::atomic<std::int64_t> firstAt{0};
std::atomic<unsigned> deadline{0};
std::atomic<TerminalPolicy> terminalPolicy{TerminalPolicy::ControlledAppExit};
std::atomic<bool> recoveryReady{false};
struct RecoveryApi {
 uint32_t (*version)() = nullptr;
 uint64_t (*generation)() = nullptr;
 unsigned (*pending)() = nullptr;
 void (*stopAudio)() = nullptr;
 int (*faultSnapshot)(mpv_host_fault_record*) = nullptr;
 void* loadFile = nullptr;
} recovery;
bool HasRecoveryAbi() {
 recovery.version = reinterpret_cast<uint32_t(*)()>(ResolveMpvSymbol("mpv_host_recovery_api_version"));
 recovery.generation = reinterpret_cast<uint64_t(*)()>(ResolveMpvSymbol("mpv_host_recovery_generation"));
 recovery.pending = reinterpret_cast<unsigned(*)()>(ResolveMpvSymbol("mpv_host_recovery_audio_pending"));
 recovery.stopAudio = reinterpret_cast<void(*)()>(ResolveMpvSymbol("mpv_host_recovery_stop_audio"));
 recovery.faultSnapshot = reinterpret_cast<int(*)(mpv_host_fault_record*)>(ResolveMpvSymbol("mpv_host_fault_snapshot"));
 recovery.loadFile = ResolveMpvSymbol("mpv_host_loadfile_async");
 return recovery.version && recovery.generation && recovery.pending && recovery.stopAudio && recovery.faultSnapshot && recovery.loadFile &&
     recovery.version() == MPV_HOST_RECOVERY_ABI_VERSION;
}
std::atomic<const char*> failureCode{nullptr};
std::mutex configureMutex;
std::string configuredRoot;
mpv_ohcodec_terminal_record record{};
mpv_host_fault_record faultRecord{sizeof(mpv_host_fault_record),0,0};
std::atomic_flag recordWriter=ATOMIC_FLAG_INIT;
std::int64_t Now(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
void Observe(){
 if(firstAt.load(std::memory_order_acquire)||state.load(std::memory_order_acquire)<2)return;
 mpv_ohcodec_terminal_record r{};r.size=sizeof(r);r.abi_version=MPV_OHCODEC_TERMINAL_ABI_VERSION;
 if(mpv_ohcodec_terminal_snapshot(&r)!=1)return;
 // 先拒绝旧代操作；归属快照尚在发布时也不能重新放行。
 terminalObserved.store(true,std::memory_order_release);
 // 不等待其他观察者；首个写者按 release 发布完整快照。
 if(recordWriter.test_and_set(std::memory_order_acquire))return;
 record=r;
 if(recovery.faultSnapshot){
  mpv_host_fault_record fault{sizeof(fault),0,0};
  if(recovery.faultSnapshot(&fault)==1 && fault.session_id && fault.load_generation)faultRecord=fault;
 }
 RecordFault(2,r.platform_error,r.stage,faultRecord.session_id,faultRecord.load_generation);
 firstAt.store(Now(),std::memory_order_release);state.store(4,std::memory_order_release);
}
void Receiver(const mpv_ohcodec_terminal_record*,void*){}
void Monitor(){for(;;){if(state.load(std::memory_order_acquire)==3)return;Observe();auto first=firstAt.load(std::memory_order_acquire);if(terminalPolicy.load()==TerminalPolicy::ControlledAppExit && first&&Now()-first>=deadline.load())std::_Exit(86);std::this_thread::sleep_for(std::chrono::milliseconds(10));}}
void RecoverAudio() {
 for (;;) {
  if (state.load()==3) return;
  if (state.load()==4) {
   // 平台 Stop 可阻塞；此专用线程不占 UI 或 NAPI 共用工作池。
   recovery.stopAudio();
   if (recovery.generation()>1 && recovery.pending()==0) {
    recoveryReady.store(true,std::memory_order_release);
    return;
   }
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
 }
}
}
void RecordSessionFault(int error,unsigned stage,std::uint64_t session,std::uint64_t load) {
 RecordFault(1,error,stage,session,load);
}
FaultHistory Faults() { std::lock_guard<std::mutex> lock(faultMutex);return faultHistory; }
const char* Configure(const std::string&filesDir,unsigned ms,TerminalPolicy policy){
 if(policy!=TerminalPolicy::ControlledAppExit && policy!=TerminalPolicy::PreserveHost)return "RUNTIME_CONFIG_INVALID";
 // filesDir 仅标识应用运行时；私有 SMB 流不依赖 Samba 配置或状态目录。
 if(ms<1000||ms>10000||filesDir.empty()||filesDir.front()!='/')return "RUNTIME_CONFIG_INVALID";
 std::lock_guard<std::mutex>lock(configureMutex);
 if(state.load()!=0){if(configuredRoot!=filesDir||deadline.load()!=ms||terminalPolicy.load()!=policy)return "RUNTIME_CONFIG_CONFLICT";if(state.load()==2)return nullptr;if(state.load()==4)return "PLAYER_TERMINAL";return failureCode.load()?failureCode.load():"RUNTIME_NOT_READY";}
 state=1;configuredRoot=filesDir;deadline=ms;terminalPolicy=policy;
 auto fail=[](const char*code){failureCode.store(code);state.store(3,std::memory_order_release);return code;};
 if(policy==TerminalPolicy::PreserveHost && !HasRecoveryAbi())return fail("RUNTIME_RECOVERY_UNAVAILABLE");
 if(mpv_ohcodec_terminal_api_version()!=MPV_OHCODEC_TERMINAL_ABI_VERSION)return fail("RUNTIME_ABI_MISMATCH");
 mpv_ohcodec_terminal_config t{};t.size=sizeof(t);t.abi_version=MPV_OHCODEC_TERMINAL_ABI_VERSION;t.handler=Receiver;
 if(mpv_ohcodec_terminal_register(&t))return fail("RUNTIME_TERMINAL_REGISTER_FAILED");
 try{std::thread(Monitor).detach();if(policy==TerminalPolicy::PreserveHost)std::thread(RecoverAudio).detach();}catch(...){return fail("RUNTIME_MONITOR_FAILED");}
 if(mpv_ohcodec_terminal_enable())return fail("RUNTIME_TERMINAL_ENABLE_FAILED");
 state.store(2,std::memory_order_release);return nullptr;
}
Status Snapshot(){
 Observe();Status s{};s.state=state.load(std::memory_order_acquire);s.deadlineMs=deadline.load();s.firstObservedMs=firstAt.load(std::memory_order_acquire);
 s.preservesHost=terminalPolicy.load()==TerminalPolicy::PreserveHost;
 if(terminalObserved.load(std::memory_order_acquire)) {
  s.state=4;
  if(s.preservesHost)s.recoveryState=1;
 }
 if(s.firstObservedMs && s.preservesHost)
  s.recoveryState=recoveryReady.load(std::memory_order_acquire)?2:Now()-s.firstObservedMs>=s.deadlineMs?3:1;
 if(s.firstObservedMs){s.state=4;s.platformError=record.platform_error;s.stage=record.stage;s.ownerTag=record.owner_tag;s.faultSession=faultRecord.session_id;s.faultLoad=faultRecord.load_generation;}return s;
}
const char* AdmissionError(bool recoverySession){
 auto s=Snapshot();
 if(s.state==4 && recoverySession && s.preservesHost)
  return s.recoveryState==2?nullptr:"PLAYER_RECOVERY_PENDING";
 return s.state==4?"PLAYER_TERMINAL":s.state==2?nullptr:"RUNTIME_NOT_READY";
}
void ParkIfTerminal(bool recoverySession){
 auto s=Snapshot();
 if(s.state==4 && !(recoverySession && s.preservesHost && s.recoveryState==2))
  for(;;)std::this_thread::sleep_for(std::chrono::seconds(1));
}
std::uint64_t CaptureGeneration(){
 auto s=Snapshot();
 if(s.state==2) {
  if(!s.preservesHost)return 1;
  // 核心先退休旧代，随后才发布 terminal record；不能在该窗口放行新代。
  return recovery.generation()==1?1:0;
 }
 return s.state==4 && s.preservesHost && s.recoveryState==2?recovery.generation():0;
}
const char* SessionAdmissionError(std::uint64_t generation,bool compatible){
 auto s=Snapshot();
 if(!generation)return "RUNTIME_NOT_READY";
 if(s.state==2) {
  if(generation!=1 || (s.preservesHost && recovery.generation()!=generation))return "PLAYER_TERMINAL";
  return nullptr;
 }
 if(s.state==4 && compatible && s.preservesHost && generation>1 && generation==recovery.generation())
  return s.recoveryState==2?nullptr:"PLAYER_RECOVERY_PENDING";
 return s.state==4?"PLAYER_TERMINAL":"RUNTIME_NOT_READY";
}
}

#else
namespace vidall::runtime {
void* ResolveMpvSymbol(const char*){return nullptr;}
void RecordSessionFault(int,unsigned,std::uint64_t,std::uint64_t){}
FaultHistory Faults(){return {};}
const char* Configure(const std::string&,unsigned,TerminalPolicy){return "FEATURE_UNSUPPORTED";}
Status Snapshot(){return {0,0,0,0,0,0};}
const char* AdmissionError(bool){return "FEATURE_UNSUPPORTED";}
void ParkIfTerminal(bool){}
std::uint64_t CaptureGeneration(){return 0;}
const char* SessionAdmissionError(std::uint64_t,bool){return "FEATURE_UNSUPPORTED";}
}
#endif
