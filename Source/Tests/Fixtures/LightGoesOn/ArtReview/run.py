"""已发布作者基线的隔离材质/几何复核；默认仅CPU预检。"""
import argparse,copy,hashlib,json,os,re,shutil,subprocess,sys
from pathlib import Path
from datetime import datetime,timezone,timedelta
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine')
M=W/'LightGoesOnSliceDemoProject'
INPUTS=Path(__file__).resolve().parent/'Inputs'
F=W/'RuntimeSnapshots/RendererD5_Scene280_20261204'
SOURCE=W/'ForestEngine/ForestEngine'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnRefinement_20261203'
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'Shadow308'))
from guard308 import require_idle
def read(p):return json.loads(p.read_text('utf-8-sig'))
def enc(d):return (json.dumps(d,ensure_ascii=False,indent=2)+'\n').encode('utf8')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def component(s,e,c):return next(x for a in s['entities'] if a['id']==e for x in a['components'] if x['id']==c)
def main():
 p=argparse.ArgumentParser(description=__doc__)
 p.add_argument('--candidate',type=Path)
 p.add_argument('--stage-project',required=True,type=Path)
 p.add_argument('--baseline-manifest',required=True,type=Path)
 p.add_argument('--engine-root',type=Path,default=F)
 p.add_argument('--editor-sha',default='d5cc3c85677486ddcb24089c8305871797992a1f268b3ac1b7756db12c3be37f')
 p.add_argument('--output',required=True,type=Path)
 p.add_argument('--execute',action='store_true')
 a=p.parse_args();out=a.output.resolve();S=a.stage_project.resolve(strict=True);engine=a.engine_root.resolve(strict=True)
 assert E.resolve() in out.parents and not out.exists()
 manifest=read(a.baseline_manifest)
 owner=read(S.parent/'owner.json')
 assert S.parent.parent==Path.home()/'AppData/Local/Temp' and re.fullmatch('ForestArtReview_[0-9a-f]{32}',S.parent.name)
 assert owner['project']==str(S) and owner['sourceProject']==str(M) and owner['baselineManifestSHA256']==sha(a.baseline_manifest)
 assert Path(owner['output']) in out.parents
 protected={**manifest['protected'],**{x['path']:x['sha256'] for x in manifest['files']}}
 protected['Scenes/LightGoesOn.json']=manifest['sceneSHA256']
 assert all(sha(M/k)==h for k,h in protected.items())
 rels=['Scenes/LightGoesOn.json','Tools/lighting_profiles.json','Scripts/slice_lighting_profile.lua','ProjectSettings/RenderSettings.json']
 before={k:(S/k).read_bytes() for k in rels}
 assert sha(S/rels[0])==manifest['sceneSHA256']
 assert sha(engine/'Release/ForestEditor.exe')==a.editor_sha
 scene=read(M/rels[0]);ref=read(INPUTS/'reference.json')
 cameras=[c for e in scene['entities'] for c in e['components'] if c['type']=='Script' and c['data'].get('entry')=='CameraFollow']
 assert len(cameras)==1
 assert all(cameras[0]['data']['fields'].get(k)==v for k,v in ref['expectedCameraFollowFields'].items())
 assert not any(e['id']==ref['entity'] for e in scene['entities'])
 qa=copy.deepcopy(ref['qaEntity'])
 c=next(c for c in qa['components'] if c['id']==ref['component'])
 assert c['data']==ref['beforeData'];c['data']=ref['afterData'];c['enabled']=True
 scene['entities'].append(qa)
 # 仅隔离观察用站位；正式作者出生点与真实瞄准相机不改。
 player='38dbe7af-653a-4aeb-bfa7-1ca72e2b972c'
 c=next(c for e in scene['entities'] if e['id']==player for c in e['components'] if c['type']=='Transform')
 c['data']=copy.deepcopy(ref['actorTransform'])
 assert c['data']['position']==[28.7,0.04,-11.65]
 for k,h in ref['requiresUnchangedFiles'].items():assert sha(S/k)==h
 assert sha(S/'Scripts/reference_aim302.lua')=='70f3c0250c51a976bb10359a8a3e2a91345773eb67f5f63d8fc103dbe50062b9'
 runtime={k:(M/k,h) for k,h in protected.items() if k.startswith('Assets/')}
 delta=None;replacements={}
 if a.candidate:
  candidate=a.candidate.resolve(strict=True);assert W/'.scratch' in candidate.parents
  if (candidate/'runtime_replacements.json').exists():replacements=read(candidate/'runtime_replacements.json')
  delta=read(candidate/'renderer_delta.json')
  for row in delta:
   c=component(scene,row['entity'],row['component']);assert c['type']=='ModelRenderer' and c['data']['model']['guid']==row['requireModel']
   assert all(c['data'].get(k)==v for k,v in row['before'].items())
   c['data'].update(copy.deepcopy(row['after']))
  for k,h in read(candidate/'runtime_manifest.json').items():
   assert k.startswith('Assets/') and '..' not in Path(k).parts
   assert k not in runtime or k in replacements
   runtime[k]=(candidate/'Runtime'/k,h)
  assert all(k in runtime and sha(M/k)==h and sha(S/k)==h for k,h in replacements.items())
  protected.update(replacements)
 assert all(sha(src)==h for src,h in runtime.values())
 for k,(_,h) in runtime.items():
  if (S/k).exists():assert sha(S/k)==replacements.get(k,h),k
 trial={k:(enc(scene) if k==rels[0] else (M/k).read_bytes()) for k in rels}
 report={'date':datetime.now(timezone(timedelta(hours=8))).date().isoformat(),'type':'Isolated native art comparison','mainSceneSHA256':sha(M/rels[0]),'baselineManifestSHA256':sha(a.baseline_manifest),'engineRoot':str(engine),'editorSHA256':a.editor_sha,'candidate':str(a.candidate) if a.candidate else None,'runtimeReplacements':replacements,'trialSHA256':{k:hashlib.sha256(v).hexdigest() for k,v in trial.items()},'scope':'Published author scene with exact reference302 QA input, isolated actor start and selected art delta. Explicit coherent engine root; authored light/fog/exposure unchanged. No formal spawn, full pixel or full gameplay acceptance.'}
 if not a.execute:print(json.dumps(report,indent=2));return
 require_idle();out.mkdir(parents=True)
 (out/'runner.py.txt').write_bytes(Path(__file__).read_bytes())
 (out/'setup.json').write_bytes(enc(report));created=[];originals={};ours={};native=None;observed=False
 try:
  for k,(src,h) in runtime.items():
   dest=S/k
   if k in replacements:
    backup=S.parent/'original-assets'/out.name/k
    assert not backup.exists();backup.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(dest,backup)
    assert sha(backup)==replacements[k];originals[k]=backup;shutil.copy2(src,dest)
   elif not dest.exists():dest.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(src,dest);created.append((dest,h))
  for k,v in trial.items():(S/k).write_bytes(v)
  ours={k:sha(S/k) for k in rels}
  plan={'mode':'play','giMode':'clipmapDDGI','endAfterAcceptedFrames':4164,'events':[],'captures':[{'afterAcceptedFrames':n,'display':True,'giViews':False} for n in (4096,4160)]}
  (out/'event_plan.json').write_bytes(enc(plan))
  env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
  env['FORESTENGINE_AUTOPLAY_CAMERA_POSE']='26.716864 1.814972 -11.161741 -7.936721 -0.987650 0'
  require_idle()
  subprocess.run([sys.executable,'-B',str(SOURCE/'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'),'--editor',str(engine/'Release/ForestEditor.exe'),'--engine',str(engine),'--project',str(S),'--output',str(out/'native'),'--mode','play','--timeout','360','--gi-event-plan',str(out/'event_plan.json')],cwd=W,env=env,check=True)
  native=read(out/'native/profile-validation.json');assert native['passed']
  log=(out/'native/stdout.log').read_text('utf8',errors='replace')
  assert '[ReferenceAim302] event=TURN_DONE' in log
  observed=True
 finally:
  restored={}
  for k,v in before.items():
   if ours.get(k)==sha(S/k):(S/k).write_bytes(v);restored[k]=True
   elif hashlib.sha256(v).hexdigest()==sha(S/k):restored[k]=True
   else:restored[k]=False
  for dest,h in created:
   assert sha(dest)==h;dest.unlink()
  assetRestored={}
  for k,backup in originals.items():
   if sha(S/k)==runtime[k][1]:shutil.copy2(backup,S/k);assetRestored[k]=sha(S/k)==replacements[k]
   else:assetRestored[k]=False
  report.update(native=native,restored=restored,replacementAssetsRestored=assetRestored,mainUnchanged=all(sha(M/k)==h for k,h in protected.items()))
  report['passed']=bool(observed and native and native['passed'] and all(restored.values()) and all(assetRestored.values()) and report['mainUnchanged'])
  (out/'result.json').write_bytes(enc(report))
  assert all(restored.values()) and all(assetRestored.values()) and report['mainUnchanged'],'Unknown author drift preserved'
 print(json.dumps({'passed':report['passed'],'output':str(out)}))
if __name__=='__main__':main()
