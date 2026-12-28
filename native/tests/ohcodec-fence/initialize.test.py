"""编译真实 NativeSession::Initialize，验证隔离选项、容量降级和初始化失败。"""
from pathlib import Path
import subprocess,tempfile,os
root=Path(__file__).resolve().parents[3]
s=Path(os.environ.get('NATIVE_INITIALIZE_SOURCE',root/'packages/vidall-player/src/main/cpp/napi_init.cpp')).read_text()
start=s.index('    bool Initialize(');body=s.index('{',start);i=body+1;depth=1
while depth:
 depth+=(s[i]=='{')-(s[i]=='}');i+=1
method=s[start:i]
code=r'''
#include "session_isolation.h"
#include "render_backend_policy.h"
#include <atomic>
#include <cassert>
#include <map>
#include <memory>
#include <string>
#include <unistd.h>
bool gpu=true,fail=false,failProtocol=false;
std::string failOption;
std::map<std::string,std::string> options;
int fake_access(const char*,int) { return gpu?0:-1; }
#define access fake_access
#define OH_LOG_Print(...) ((void)0)
int mpv_set_option_string(void*,const char *key,const char *value) {
 options[key]=value;
 return (fail&&std::string(key)=="ohcodec-session-isolation") || failOption==key ? -1 : 0;
}
namespace vidall::smb {
struct Registry {
 static constexpr const char* kProtocol="vidallsmb";
 static int Open(void*,char*,void*){return 0;}
};
}
int mpv_stream_cb_add_ro(void* player,const char* name,void* context,int (*open)(void*,char*,void*)) {
 assert(player && std::string(name)=="vidallsmb" && context && open==vidall::smb::Registry::Open);
 return failProtocol ? -1 : 0;
}
struct Harness {
 vidall::smb::Registry smb_;
 bool compatible_=false;
 std::shared_ptr<int> player_=std::make_shared<int>(1);
 std::shared_ptr<vidall::runtime::SessionIsolation> isolation_,executor_;
 vidall::render::RenderBackend renderBackend_;
 std::atomic<bool> hardwareDecodingRequested_{false},hwPolicyDisabled_{false};
 /* METHOD */
};
int main() {
 { Harness h;h.player_.reset();assert(!h.Initialize("","auto","","")); }
 { Harness h;failProtocol=true;assert(!h.Initialize("","auto","",""));failProtocol=false; }
 { Harness h;gpu=false;assert(h.Initialize("","auto","",""));assert(!h.isolation_&&options.at("vo")=="libmpv"); }
 // 宿主有独立ArkUI控制层，隐藏的内置控制台不得在首帧测量字体。
 assert(options.at("load-console")=="no");
 { Harness h;options.clear();assert(h.Initialize("/fonts","no","",""));
   assert(options.at("load-console")=="no"&&options.at("sub-font-provider")=="none");
   assert(options.at("sub-fonts-dir")=="/fonts"&&!options.count("sid")); }
 { Harness h;options.clear();assert(h.Initialize("","no","",""));assert(!options.count("vidall-perf-observation")); }
 { Harness h;options.clear();assert(h.Initialize("","no","","","standard",false));assert(!options.count("vidall-perf-observation")); }
 { Harness h;options.clear();assert(h.Initialize("","no","","","standard",true));assert(options.at("vidall-perf-observation")=="yes"); }
 { Harness h;failOption="vidall-perf-observation";assert(!h.Initialize("","no","","","standard",true));failOption.clear(); }
 { Harness h;options.clear();assert(h.Initialize("","no","","","standard",false,"same-frame"));assert(!options.count("allow-delayed-peak-detect")); }
 { Harness h;assert(!h.Initialize("","no","","","standard",false,"invalid")); }
 { Harness h;assert(!h.Initialize("","no","","","standard",false,"delayed")); }
 gpu=true;options.clear();
 { Harness h;assert(h.Initialize("","no","bt.2390","auto","standard",true,"delayed"));
   assert(options.at("allow-delayed-peak-detect")=="yes"&&options.at("hdr-compute-peak")=="auto");
   assert(options.at("tone-mapping")=="bt.2390"&&!options.count("framedrop")&&!options.count("video-sync")); }
 { Harness h;options.clear();assert(h.Initialize("","no","bt.2390","auto","standard",true,"same-frame"));
   assert(!options.count("allow-delayed-peak-detect")&&options.at("hdr-compute-peak")=="auto"); }
 { Harness h;failOption="allow-delayed-peak-detect";assert(!h.Initialize("","no","","","standard",false,"delayed"));failOption.clear(); }
 { Harness h;assert(!h.Initialize("","no","","no","standard",false,"delayed")); }
 { Harness h;assert(!h.Initialize("","no","","","compatible",false,"delayed")); }
 gpu=false;
 { Harness h;failOption="load-console";assert(!h.Initialize("","no","",""));failOption.clear(); }
 gpu=true;options.clear();
 { Harness h;assert(h.Initialize("","auto","","","compatible"));
   assert(h.renderBackend_==vidall::render::RenderBackend::Software);
   assert(h.executor_&&!h.isolation_&&!h.hardwareDecodingRequested_);
   assert(options.at("hwdec")=="no"&&options.at("vo")=="libmpv"&&options.at("gpu-hwdec-interop")=="no");
   assert(!options.count("gpu-api")&&!options.count("gpu-context")&&!options.count("ohcodec-session-isolation")); }
 { Harness h;assert(!h.Initialize("","auto","","","misspelled")); }
 for (auto key : {"vo", "hwdec", "gpu-hwdec-interop"}) {
   failOption=key; Harness h;assert(!h.Initialize("","auto","","","compatible"));
 }
 failOption.clear();options.clear();
 { Harness h;assert(h.Initialize("","no","",""));assert(!h.isolation_&&options.at("gpu-hwdec-interop")=="no"); }
 { Harness h;fail=true;assert(!h.Initialize("","auto","",""));assert(h.isolation_);h.isolation_->FinishedRelease(); }
 fail=false;options.clear();
 Harness a,b,c;
 assert(a.Initialize("","auto","",""));
 assert(a.isolation_&&a.hardwareDecodingRequested_&&options.at("ohcodec-session-isolation")=="yes"&&options.at("hwdec")=="auto");
 assert(b.Initialize("","auto-safe","",""));assert(b.isolation_);
 options.clear();assert(c.Initialize("","auto","",""));
 assert(!c.isolation_&&!c.hardwareDecodingRequested_&&options.at("hwdec")=="no"&&options.at("gpu-hwdec-interop")=="no");
 assert(!options.count("ohcodec-session-isolation"));
 a.isolation_->FinishedRelease();b.isolation_->FinishedRelease();
}
'''.replace('/* METHOD */',method)
with tempfile.TemporaryDirectory() as td:
 p=Path(td);(p/'test.cpp').write_text(code)
 subprocess.run([os.environ.get('CXX','clang++'),'-std=c++17','-pthread','-I'+str(root/'native/runtime'),'-I'+str(root/'native/render'),str(p/'test.cpp'),str(root/'native/render/render_backend_policy.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True,timeout=5)
print('真实 Initialize 的兼容软件路径、隔离接入、两名额上限和错误分支通过')
