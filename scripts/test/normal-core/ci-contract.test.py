#!/usr/bin/env python3
"""真实 CI helper/子进程回归；工具与HAR夹具不冒充HarmonyOS构建。"""
import importlib.util,sys,unittest,tempfile,subprocess,json,os,hashlib,tarfile,io
from pathlib import Path
from unittest.mock import patch
HERE=Path(__file__).resolve().parent

def module(name):
 p=HERE/(name+'.py')
 if not p.exists():raise AssertionError('新增CI入口尚未实现：'+p.name)
 spec=importlib.util.spec_from_file_location(name,p);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()

class Contracts(unittest.TestCase):
 def setUp(self):
  self.tmp=tempfile.TemporaryDirectory();self.root=Path(self.tmp.name)
 def tearDown(self):self.tmp.cleanup()
 def git(self,*args):return subprocess.check_output(['git','-C',str(self.root),*args],stderr=subprocess.DEVNULL,text=True).strip()
 def repo(self):
  self.git('init','-b','main');self.git('config','user.name','CI Test');self.git('config','user.email','ci@example.invalid')
  (self.root/'a').write_text('base');self.git('add','.');self.git('commit','-m','base');base=self.git('rev-parse','HEAD');self.git('checkout','-b','feature');(self.root/'b').write_text('head');self.git('add','.');self.git('commit','-m','head');head=self.git('rev-parse','HEAD');self.git('checkout','main');self.git('merge','--no-ff','feature','-m','merge');merge=self.git('rev-parse','HEAD');return base,head,merge
 def context(self):
  base,head,merge=self.repo();env={'GITHUB_EVENT_NAME':'pull_request','GITHUB_SHA':merge,'GITHUB_REF':'refs/pull/82/merge','GITHUB_REPOSITORY':'test/repo'};event={'pull_request':{'base':{'sha':base,'ref':'main','repo':{'full_name':'test/repo'}},'head':{'sha':head,'repo':{'full_name':'test/repo'}}}};return env,event
 def test_pr_real_merge(self):
  m=module('ci-context');env,event=self.context();r=m.verify(self.root,env,event);self.assertTrue(r['passed']);self.assertEqual(r['checkoutSHA'],env['GITHUB_SHA'])
 def test_wrong_checkout(self):
  m=module('ci-context');env,event=self.context();env['GITHUB_SHA']='0'*40
  with self.assertRaises(ValueError):m.verify(self.root,env,event)
 def test_wrong_pr_parent(self):
  m=module('ci-context');env,event=self.context();event['pull_request']['head']['sha']='f'*40
  with self.assertRaises(ValueError):m.verify(self.root,env,event)
 def test_head_checkout_rejected(self):
  m=module('ci-context');env,event=self.context();env['GITHUB_SHA']=event['pull_request']['head']['sha'];self.git('checkout',env['GITHUB_SHA'])
  with self.assertRaises(ValueError):m.verify(self.root,env,event)
 def test_push_manual_merge_group(self):
  m=module('ci-context');base,head,merge=self.repo()
  for kind in ['push','workflow_dispatch','merge_group']:
   env={'GITHUB_EVENT_NAME':kind,'GITHUB_SHA':merge,'GITHUB_REF':'refs/heads/main','GITHUB_REPOSITORY':'test/repo'};event={'merge_group':{'head_sha':merge,'base_sha':base,'base_ref':'refs/heads/main'}} if kind=='merge_group' else {}
   self.assertTrue(m.verify(self.root,env,event)['passed'])
 def test_unknown_event_missing_fields(self):
  m=module('ci-context');env,event=self.context();event['pull_request']['base'].pop('sha')
  with self.assertRaises((ValueError,KeyError)):m.verify(self.root,env,event)
  env['GITHUB_EVENT_NAME']='pull_request_target'
  with self.assertRaises(ValueError):m.verify(self.root,env,event)
 def test_fork_is_explicit(self):
  m=module('ci-context');env,event=self.context();event['pull_request']['head']['repo']['full_name']='foreign/fork';self.assertFalse(m.verify(self.root,env,event)['trustedTarget'])
 def test_real_command_failure_keeps_output(self):
  m=module('ci-target');work=self.root/'work';work.mkdir();rows=[]
  with self.assertRaises(RuntimeError):m.command('build',[sys.executable,'-c','import sys;print("specific-build-failure",flush=True);sys.exit(9)'],self.root,dict(os.environ),work,rows,5)
  self.assertEqual(rows[0]['exit'],9);self.assertIn('specific-build-failure',(work/'build.log').read_text())
 def test_real_command_timeout_keeps_output(self):
  m=module('ci-target');work=self.root/'work';work.mkdir();rows=[]
  with self.assertRaises(RuntimeError):m.command('build',[sys.executable,'-c','import time;print("before-timeout",flush=True);time.sleep(2)'],self.root,dict(os.environ),work,rows,.1)
  self.assertEqual(rows[0]['exit'],'timeout');self.assertIn('before-timeout',(work/'build.log').read_text())
 def test_aggregate_skipped_failure_cancelled(self):
  m=module('ci-evidence')
  self.assertTrue(m.verdict({'host-contracts':{'result':'success'},'target-har':{'result':'success'}}))
  for result in ['skipped','failure','cancelled','']:
   self.assertFalse(m.verdict({'host-contracts':{'result':'success'},'target-har':{'result':result}}))
  self.assertFalse(m.verdict({}))
 def test_public_failure_collection(self):
  m=module('ci-evidence');out=self.root/'evidence';(out/'work').mkdir(parents=True);(out/'work/failure.log').write_text('failure at /Users/private/secret/file\n');m.finish(out,{'build':{'outcome':'failure'}},'target');text=(out/'public/failure.log').read_text();self.assertNotIn('/Users/',text);self.assertFalse(json.loads((out/'public/ci-status.json').read_text())['stepsPassed'])
 def test_missing_failure_records_not_green(self):
  m=module('ci-evidence');out=self.root/'evidence';m.finish(out,{},'host');self.assertFalse(json.loads((out/'public/ci-status.json').read_text())['stepsPassed'])
 def test_sdk_ambiguity_or_absent(self):
  m=module('ci-target')
  for text in ['', '[DEBUG] [ToolProvider] Using auto → /one (1)\n[DEBUG] [ToolProvider] Using auto → /two (2)']:
   with self.assertRaises(ValueError):m.selected_studio(text)
  self.assertEqual(m.selected_studio('[DEBUG] [ToolProvider] Using auto → /test/App.app (6.1.1.268)')[0],'/test/App.app')
 def sdk(self):
  native=self.root/'native';(native/'llvm/bin').mkdir(parents=True);(native/'sysroot').mkdir();(native/'oh-uni-package.json').write_text(json.dumps({'apiVersion':'24','version':'6.1.1.115'}));files={}
  for n in ['clang','llvm-nm','llvm-readelf']:
   p=native/'llvm/bin'/n;p.write_text('tool-'+n);p.chmod(0o755);files['llvm/bin/'+n]=sha(p)
  files['oh-uni-package.json']=sha(native/'oh-uni-package.json');return native,{'apiVersion':'24','version':'6.1.1.115','files':files}
 def test_sdk_hash_and_api_drift(self):
  m=module('ci-target');native,lock=self.sdk();self.assertTrue(m.sdk_identity(native,lock)['passed']);(native/'llvm/bin/clang').write_text('drift')
  with self.assertRaises(ValueError):m.sdk_identity(native,lock)
 def test_sdk_missing_or_wrong_api(self):
  m=module('ci-target');native,lock=self.sdk();(native/'oh-uni-package.json').write_text(json.dumps({'apiVersion':'22','version':'6.1.1.115'}))
  with self.assertRaises(ValueError):m.sdk_identity(native,lock)
  (native/'llvm/bin/llvm-nm').unlink()
  with self.assertRaises(ValueError):m.sdk_identity(native,lock)
 def test_har_wrong_missing_bridge_and_core(self):
  m=module('ci-target');base=self.root/'inputs';base.mkdir();names=['libmpv.so','libavcodec.so.62','libavformat.so.62','libavfilter.so.11','libavutil.so.60','libswresample.so.6','libswscale.so.9','libc++_shared.so'];rows=[]
  for n in names:
   p=base/n;p.write_bytes(('core-'+n).encode());rows.append({'path':n,'sha256':sha(p)})
  bridge=bytearray(64);bridge[:6]=b'\x7fELF\x02\x01';bridge[18:20]=(183).to_bytes(2,'little');bp=self.root/'bridge';bp.write_bytes(bridge);bp.with_name('libvidall_player_smb2.so').write_bytes(bridge)
  for mode in ['normal','wrong-core','missing-bridge','wrong-bridge','missing-smb','wrong-smb','duplicate']:
   har=self.root/(mode+'.har')
   with tarfile.open(har,'w:gz') as t:
    for row in rows:
     data=(base/row['path']).read_bytes();data=b'wrong' if mode=='wrong-core' and row['path']=='libmpv.so' else data;i=tarfile.TarInfo('package/libs/arm64-v8a/'+row['path']);i.size=len(data);t.addfile(i,io.BytesIO(data))
    if mode=='duplicate':
     data=b'duplicate';i=tarfile.TarInfo('package/libs/arm64-v8a/libmpv.so');i.size=len(data);t.addfile(i,io.BytesIO(data))
    if mode!='missing-bridge':
     data=b'wrong' if mode=='wrong-bridge' else bytes(bridge);i=tarfile.TarInfo('package/libs/arm64-v8a/libvidall_player_native.so');i.size=len(data);t.addfile(i,io.BytesIO(data))
    if mode!='missing-smb':
     data=bytes(bridge)+(b'drift' if mode=='wrong-smb' else b'');i=tarfile.TarInfo('package/libs/arm64-v8a/libvidall_player_smb2.so');i.size=len(data);t.addfile(i,io.BytesIO(data))
   if mode=='normal':self.assertTrue(m.verify_har(har,rows,bp)['passed'])
   else:
    with self.assertRaises(ValueError):m.verify_har(har,rows,bp)
 def test_input_missing_wrong_hash(self):
  m=module('ci-target');p=self.root/'lib';p.write_bytes(b'a');rows=[{'path':'lib','sha256':sha(p)}];m.input_bytes(self.root,rows);p.write_bytes(b'b')
  with self.assertRaises(ValueError):m.input_bytes(self.root,rows)
  p.unlink()
  with self.assertRaises(ValueError):m.input_bytes(self.root,rows)

 def test_tracked_dirty_rejected(self):
  m=module('ci-context');env,event=self.context();(self.root/'a').write_text('dirty')
  with self.assertRaises(ValueError):m.verify(self.root,env,event)
 def test_snapshot_detects_post_build_drift(self):
  m=module('ci-context');self.repo();before=m.snapshot(self.root);(self.root/'a').write_text('changed')
  with self.assertRaises(ValueError):m.assert_snapshot(self.root,before)
 def test_sdk_compile_command_drift(self):
  m=module('ci-target');native,lock=self.sdk();source=self.root/'unit.cpp';source.write_text('unit');cc=self.root/'compile_commands.json';compiler=native/'llvm/bin/clang';command=str(compiler)+' --sysroot='+str(native/'sysroot')+' -c '+str(source)
  cc.write_text(json.dumps([{'file':str(source),'command':command,'directory':str(self.root)}]));self.assertTrue(m.compiled_sources(self.root,cc,native))
  cc.write_text(json.dumps([{'file':str(source),'command':'/wrong/clang --sysroot=/wrong/sysroot -c '+str(source),'directory':str(self.root)}]))
  with self.assertRaises(ValueError):m.compiled_sources(self.root,cc,native)
 def runner_fixture(self):
  m=module('ci-target');self.repo();base=self.root/'release/inputs/004-normal-core';base.mkdir(parents=True);libraries=[]
  for name in m.NAMES:
   p=base/name;p.write_text(name);libraries.append({'path':name,'sha256':sha(p)})
  (base/'manifest.json').write_text(json.dumps({'libraries':libraries}));audit=self.root/'scripts/audit';audit.mkdir(parents=True);(audit/'normal-core-verify.py').write_text('print("audit passed")')
  tools=self.root/'fake-tools';tools.mkdir();tool=tools/'devecocli';tool.write_text('#!'+sys.executable+'\nimport os,sys,time\nprint("fake-cli-run:"+" ".join(sys.argv[1:]),flush=True)\nmode=os.environ["TEST_MODE"]\nif mode=="timeout":time.sleep(5)\nif mode=="clean-fail" and "clean" in sys.argv:sys.exit(7)\nif mode=="build-fail" and "clean" not in sys.argv:sys.exit(9)\n');tool.chmod(0o755)
  self.git('add','.');self.git('commit','-m','fixture');return m,base,{**os.environ,'PATH':str(tools)+os.pathsep+os.environ['PATH']}
 def test_full_runner_failures(self):
  m,base,env=self.runner_fixture()
  for mode in ['clean-fail','build-fail','timeout','missing-har']:
   out=self.root/('evidence-'+mode);child={**env,'TEST_MODE':mode}
   with patch.object(m,'discover_sdk',return_value=(child,self.root/'native')):r=m.execute(self.root,out,child,timeout=1.5)
   self.assertFalse(r['passed'],mode);self.assertTrue((out/'work/target-result.json').is_file());self.assertIn('fake-cli-run',(out/'work/clean.log').read_text())
   if mode=='build-fail':self.assertEqual(r['commands'][-1]['exit'],9)
   if mode=='missing-har':self.assertIn('唯一HAR',r['error'])
 def test_full_runner_stale_compile_or_bridge_rejected(self):
  m,base,env=self.runner_fixture();child={**env,'TEST_MODE':'fake-success'}
  for name in ['packages/vidall-player/.cxx/default/default/debug/arm64-v8a/compile_commands.json','packages/vidall-player/build/default/intermediates/stripped_native_libs/default/arm64-v8a/libvidall_player_native.so']:
   p=self.root/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('stale')
   with patch.object(m,'discover_sdk',return_value=(child,self.root/'native')):r=m.execute(self.root,self.root/'evidence',child)
   self.assertFalse(r['passed']);self.assertIn('clean后',r['error']);self.assertNotIn('har-build',[c['name'] for c in r['commands']]);p.unlink()
 def test_full_runner_missing_input_before_clean(self):
  m,base,env=self.runner_fixture();(base/'libmpv.so').unlink();child={**env,'TEST_MODE':'fake-success'}
  with patch.object(m,'discover_sdk',return_value=(child,self.root/'native')):r=m.execute(self.root,self.root/'evidence',child)
  self.assertFalse(r['passed']);self.assertNotIn('clean',[c['name'] for c in r['commands']])
 def test_host_evidence_requires_suite_and_context(self):
  m=module('ci-evidence');out=self.root/'evidence';r=m.finish(out,{s:{'outcome':'success'} for s in ['context','dependencies','contracts','host']},'host');self.assertFalse(r['stepsPassed'])

 def test_host_manifest_requires_new_audio_and_frame_checks(self):
  m=module('ci-evidence');expected=json.loads((HERE/'host-checks.json').read_text())['checks']
  required={'first-frame-event','audio-output-reuse-compile','audio-output-reuse','experimental-audio-adapter','survival-runtime-permanent-stop','audio-capacity-compile','audio-capacity-unknown','audio-capacity-quiescent'}
  self.assertTrue(required <= set(expected))
  checks=[{'name':name,'passed':True,'exit':code,'expectedExit':code} for name,code in expected.items()]
  self.assertTrue(m.host_checks_passed({'passed':True,'checks':checks}))
  for name in required:
   self.assertEqual(expected[name],0)
   self.assertFalse(m.host_checks_passed({'passed':True,'checks':[r for r in checks if r['name']!=name]}),name)

 def test_host_finish_rejects_post_context_change(self):
  m=module('ci-evidence');identity=module('ci-context');self.repo();before=identity.snapshot(self.root);out=self.root/'evidence';(out/'work').mkdir(parents=True);(out/'suite/public').mkdir(parents=True)
  (out/'work/context.json').write_text(json.dumps({'passed':True,**before}));checks=[{'name':name,'passed':True,'exit':code,'expectedExit':code} for name,code in json.loads((HERE/'host-checks.json').read_text())['checks'].items()];self.assertEqual(len(checks),102)
  (out/'suite/public/summary.json').write_text(json.dumps({'passed':True,'checks':checks}));(out/'suite/public/source-identities.json').write_text('{}')
  for c in checks:(out/'suite/public'/(c['name']+'.log')).write_text('PASS')
  (out/'suite/public/index.json').write_text('{}');steps={s:{'outcome':'success'} for s in ['context','dependencies','contracts','host']}
  with patch.object(m,'ROOT',self.root):
   self.assertFalse(m.finish(out,steps,'host')['stepsPassed'])
   (out/'work/schema-result.json').write_text(json.dumps({'passed':True}))
   self.assertTrue(m.finish(out,steps,'host')['stepsPassed']);self.assertIn('host/index.json',[r['path'] for r in json.loads((out/'public/index.json').read_text())['files']])
   # 完整性必须按名字与退出码核对，同样数量的伪造成功不得过门禁。
   for mode in ['missing','extra','duplicate','replacement','skipped','disabled','wrong-expected','failed','summary-failed','missing-log']:
    mutated=json.loads(json.dumps(checks));summary_passed=True
    if mode=='missing':mutated.pop()
    elif mode=='extra':mutated.append(mutated[0].copy())
    elif mode=='duplicate':mutated[-1]=mutated[0].copy()
    elif mode=='replacement':
     mutated[-1]['name']='invented-check';(out/'suite/public/invented-check.log').write_text('PASS')
    elif mode=='skipped':mutated[0]['skipped']=True
    elif mode=='disabled':mutated[0]['disabled']=True
    elif mode=='wrong-expected':mutated[0].update(exit=7,expectedExit=7)
    elif mode=='failed':mutated[0]['passed']=False
    elif mode=='summary-failed':summary_passed=False
    elif mode=='missing-log':(out/'suite/public'/(checks[0]['name']+'.log')).unlink()
    (out/'suite/public/summary.json').write_text(json.dumps({'passed':summary_passed,'checks':mutated}))
    self.assertFalse(m.finish(out,steps,'host')['stepsPassed'],mode)
    if mode=='missing-log':(out/'suite/public'/(checks[0]['name']+'.log')).write_text('PASS')
   (out/'suite/public/summary.json').write_text(json.dumps({'passed':True,'checks':checks}))
   (self.root/'a').write_text('dirty');self.assertFalse(m.finish(out,steps,'host')['stepsPassed']);self.git('checkout','--','a');self.git('commit','--allow-empty','-m','same tree new commit');self.assertFalse(m.finish(out,steps,'host')['stepsPassed'])

 def test_discover_uses_real_clean_output_not_docs_catalog(self):
  m=module('ci-target');work=self.root/'work';work.mkdir();native,lock=self.sdk();studio=self.root/'Fake.app';actual=studio/'Contents/sdk/default/openharmony/native';actual.parent.mkdir(parents=True);native.rename(actual)
  rows=[];calls=[]
  def execute(name,args,root,env,work,rows,timeout):
   calls.append(args);return '1.3.4\n'
  clean='[DEBUG] [ToolProvider] /unused/App.app => version 6.0.0\n[DEBUG] [ToolProvider] Using auto → '+str(studio)+' (6.1.1.268)\nClean completed successfully.\n'
  with patch.object(m,'command',side_effect=execute):child,found=m.discover_sdk(self.root,dict(os.environ),work,rows,lock,clean)
  self.assertEqual(found,actual.resolve());self.assertEqual(child['DEVECO_CLI_STUDIO_PATH'],str(studio.resolve()));self.assertEqual(calls,[['devecocli','--version']])
  # 真实CI目录输出既无ToolProvider也无路径，不能作为选择证据。
  catalog='  harmonyos-guides     开发指南\n  harmonyos-references API参考\n'
  for text in [catalog,clean+'[DEBUG] [ToolProvider] Using auto → /second/App.app (6.1.1.268)\n']:
   with patch.object(m,'command',side_effect=execute):
    with self.assertRaises(ValueError):m.discover_sdk(self.root,dict(os.environ),work,rows,lock,text)
 def test_clean_then_identity_failure_stops_build(self):
  m,base,env=self.runner_fixture();child={**env,'TEST_MODE':'fake-success'}
  for mode in ['missing-selection','wrong-sdk-hash']:
   with patch.object(m,'discover_sdk',side_effect=ValueError(mode)):r=m.execute(self.root,self.root/('result-'+mode),child)
   self.assertFalse(r['passed']);self.assertEqual([c['name'] for c in r['commands']],['clean']);self.assertEqual(r['commands'][0]['exit'],0)
   self.assertEqual(set(r['inputsBefore']),m.NAMES)
 def test_sdk_explicit_and_multiple_candidates(self):
  m=module('ci-target')
  text='[DEBUG] [ToolProvider] /old/App.app => version 6.0.0\n[DEBUG] [ToolProvider] /current/App.app => version 6.1.1.268\n[DEBUG] [ToolProvider] Using auto → /current/App.app (6.1.1.268)'
  self.assertEqual(m.selected_studio(text)[0],'/current/App.app')
  self.assertEqual(m.selected_studio('[DEBUG] [ToolProvider] Using DEVECO_CLI_STUDIO_PATH → /chosen/App.app')[0],'/chosen/App.app')

 def test_real_execute_clean_resolver_semantics(self):
  m,base,env=self.runner_fixture();native,lock=self.sdk();studio=self.root/'Studio.app';actual=studio/'Contents/sdk/default/openharmony/native';actual.parent.mkdir(parents=True);native.rename(actual)
  helpers=self.root/'helpers';helpers.mkdir()
  for name in ['ci-context.py','normalize-har.py']:(helpers/name).write_bytes((HERE/name).read_bytes())
  (helpers/'ci-toolchain-lock.json').write_text(json.dumps(lock));m.HERE=helpers
  sources=['packages/vidall-player/src/main/cpp/napi_init.cpp','native/runtime/process_runtime.cpp','native/smb/mpv_smb_stream.cpp']
  for name in sources:p=self.root/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('source')
  self.git('add','.');self.git('commit','-m','SDK fixture')
  output=self.root/'packages/vidall-player/build/default/outputs/default';cc=self.root/'packages/vidall-player/.cxx/default/default/debug/arm64-v8a/compile_commands.json';bridge=self.root/'packages/vidall-player/build/default/intermediates/stripped_native_libs/default/arm64-v8a/libvidall_player_native.so'
  selection='[DEBUG] [ToolProvider] Using auto → '+str(studio)+' (6.1.1.268)\n'
  catalog='harmonyos-guides\nharmonyos-references\nbest-practices\nharmonyos-faqs\nharmonyos-releases\nharmonyos-roadmap\n'
  for mode in ['normal','no-selection','ambiguous','clean-fail','wrong-hash']:
   calls=[]
   def execute(name,args,root,child,work,rows,timeout):
    args=[str(a) for a in args];calls.append(args);code=0;text='OK'
    if args==['devecocli','docs','catalog']:text=catalog
    elif args==['devecocli','--version']:text='1.3.4'
    elif args==['devecocli','build','clean']:
     text=selection if mode!='no-selection' else catalog
     if mode=='ambiguous':text+='[DEBUG] [ToolProvider] Using auto → /second/Studio.app (6.1.1.268)\n'
     if mode=='clean-fail':code=7
     if mode=='wrong-hash':(actual/'llvm/bin/clang').write_text('drift')
     for p in [cc,bridge,bridge.with_name('libvidall_player_smb2.so'),*output.glob('*.har')]:p.unlink(missing_ok=True)
    elif args==['devecocli','build','--modules','vidall_player@default']:
     self.assertEqual(child['DEVECO_CLI_STUDIO_PATH'],str(studio.resolve()))
     blob=bytearray(64);blob[:6]=b'\x7fELF\x02\x01';blob[18:20]=(183).to_bytes(2,'little');bridge.parent.mkdir(parents=True,exist_ok=True);bridge.write_bytes(blob);bridge.with_name('libvidall_player_smb2.so').write_bytes(blob);output.mkdir(parents=True,exist_ok=True)
     with tarfile.open(output/'fixture.har','w:gz') as t:
      for n in sorted(m.HAR_NAMES):
       data=bytes(blob) if n in m.BUILT_NAMES else (base/n).read_bytes();item=tarfile.TarInfo('package/libs/arm64-v8a/'+n);item.size=len(data);t.addfile(item,io.BytesIO(data))
     cc.parent.mkdir(parents=True,exist_ok=True);cc.write_text(json.dumps([{'file':str(self.root/n),'arguments':[str(actual/'llvm/bin/clang'),'--sysroot='+str(actual/'sysroot'),'-c',str(self.root/n)]} for n in sources]))
    (work/(name+'.log')).write_text(text);rows.append({'name':name,'exit':code,'passed':code==0})
    if code:raise RuntimeError(name+' 失败：'+str(code))
    return text
   with patch.object(m,'command',side_effect=execute):r=m.execute(self.root,self.root/('result-'+mode),env)
   if mode=='normal':
    self.assertTrue(r['passed'],r.get('error'));self.assertEqual([c['name'] for c in r['commands']],['clean','devecocli-version','input-audit','har-build']);self.assertEqual(r['sourceBefore'],r['sourceAfter'])
   else:self.assertFalse(r['passed']);self.assertNotIn('har-build',[c['name'] for c in r['commands']])
   self.assertEqual(calls.count(['devecocli','build','clean']),1);self.assertNotIn(['devecocli','docs','catalog'],calls)

if __name__=='__main__':unittest.main()
