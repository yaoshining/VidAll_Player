#include "process_runtime.h"
#include <mpv/ohcodec_terminal.h>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sys/stat.h>

// 故意不提供 Samba ABI 替身：任何启动期引用在链接时即失败。
static std::atomic<bool> terminal{false};
static int registrations=0,enables=0,failure=0;
extern "C" uint32_t mpv_ohcodec_terminal_api_version(){return failure==1?0:MPV_OHCODEC_TERMINAL_ABI_VERSION;}
extern "C" int mpv_ohcodec_terminal_register(const mpv_ohcodec_terminal_config*){registrations++;return failure==2?-1:0;}
extern "C" int mpv_ohcodec_terminal_enable(){enables++;return failure==3?-1:0;}
extern "C" int mpv_ohcodec_terminal_snapshot(mpv_ohcodec_terminal_record*r){if(!terminal)return 0;r->platform_error=-4;r->stage=1;r->owner_tag=7;return 1;}
int main(int argc,char**argv){
 assert(argc==3);std::string mode=argv[1],root=argv[2];assert(!mkdir(root.c_str(),0700));
 if(mode=="no-policy"){assert(std::string(vidall::runtime::AdmissionError())=="RUNTIME_NOT_READY");assert(!registrations);puts("PASS");return 0;}
 if(mode=="abi")failure=1;if(mode=="register")failure=2;if(mode=="enable")failure=3;
 if(mode=="invalid-config"||mode=="invalid-deadline"){
  auto rc=vidall::runtime::Configure(mode=="invalid-config"?"relative":root,mode=="invalid-deadline"?999:1000);
  assert(rc&&std::string(rc)=="RUNTIME_CONFIG_INVALID");assert(vidall::runtime::Snapshot().state==0);assert(!registrations&&!enables);puts("PASS");return 0;
 }
 const auto oldDir=root+"/vidall-runtime-v1";
 if(mode=="obsolete-resource"){
  assert(!mkdir(oldDir.c_str(),0700));std::ofstream(oldDir+"/smb.conf")<<"old config must not be read or changed";
 }
 auto rc=vidall::runtime::Configure(root,1000);
 if(failure){assert(rc);assert(vidall::runtime::AdmissionError());assert(vidall::runtime::Snapshot().state==3);
  auto error=std::string(rc);int oldRegisters=registrations,oldEnables=enables;failure=0;
  auto retry=vidall::runtime::Configure(root,1000);assert(retry&&std::string(retry)==error);assert(registrations==oldRegisters&&enables==oldEnables);
  auto conflict=vidall::runtime::Configure(root,2000);assert(conflict&&std::string(conflict)=="RUNTIME_CONFIG_CONFLICT");puts("PASS");return 0;}
 assert(!rc);assert(!vidall::runtime::AdmissionError());
 assert(!vidall::runtime::Configure(root,1000));assert(registrations==1&&enables==1);
 assert(vidall::runtime::Configure(root,2000));assert(vidall::runtime::Configure(root+"/different",1000));
 if(mode=="obsolete-resource"){
  std::string previous;std::ifstream old(oldDir+"/smb.conf");std::getline(old,previous);
  assert(previous=="old config must not be read or changed");
 }else{
  assert(mode=="normal");struct stat info{};assert(lstat(oldDir.c_str(),&info)==-1);
 }
 puts("PASS");return 0;
}
