"""室外固定相机Preview；只改隔离作者副本，退出恢复；不改引擎。"""
import argparse,copy,hashlib,json,os,re,shutil,subprocess,sys
from pathlib import Path
from datetime import datetime,timezone,timedelta
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');M=W/'LightGoesOnSliceDemoProject'
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'Shadow308'))
from guard308 import require_idle
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def enc(d):return (json.dumps(d,ensure_ascii=False,indent=2)+'\n').encode('utf8')
def merge(a,b):
 for k,v in b.items():
  if isinstance(v,dict):merge(a[k],v)
  else:a[k]=copy.deepcopy(v)
def main():
 p=argparse.ArgumentParser(description=__doc__)
 for name in ('stage-project','baseline-manifest','engine-root','output'):p.add_argument('--'+name,required=True,type=Path)
 p.add_argument('--editor-sha',required=True);p.add_argument('--camera',required=True,nargs=6,type=float)
 p.add_argument('--environment',type=Path);p.add_argument('--entities',type=Path);p.add_argument('--fov',type=float,default=55.0);p.add_argument('--candidate',type=Path);p.add_argument('--frames',type=int,default=1536);p.add_argument('--execute',action='store_true')
 p.add_argument('--component-delta',type=Path)
 a=p.parse_args();S=a.stage_project.resolve(strict=True);out=a.output.resolve();engine=a.engine_root.resolve(strict=True);m=read(a.baseline_manifest);owner=read(S.parent/'owner.json')
 assert S.parent.parent==Path.home()/'AppData/Local/Temp' and re.fullmatch('ForestArtReview_[0-9a-f]{32}',S.parent.name)
 assert owner['project']==str(S) and owner['sourceProject']==str(M) and owner['baselineManifestSHA256']==sha(a.baseline_manifest)
 assert Path(owner['output']) in out.parents and not out.exists()
 expected={**m['protected'],**m.get('candidate',{}),**{x['path']:x['sha256'] for x in m['files']},'Scenes/LightGoesOn.json':m['sceneSHA256']}
 assert all(sha(M/k)==h for k,h in expected.items())
 assert sha(engine/'Release/ForestEditor.exe')==a.editor_sha
 scene=read(S/'Scenes/LightGoesOn.json');before=(S/'Scenes/LightGoesOn.json').read_bytes();assert sha(S/'Scenes/LightGoesOn.json')==m['sceneSHA256']
 for e in scene['entities']:
  for c in e['components']:
   if c['type']=='Camera':c['data']['fov']=a.fov
 if a.environment:merge(scene['settings']['environment'],read(a.environment))
 if a.component_delta:
  for row in read(a.component_delta):
   c=next(c for e in scene['entities'] if e['id']==row['entity'] for c in e['components'] if c['id']==row['component'])
   assert all(c['data'].get(k)==v for k,v in row['before'].items());c['data'].update(copy.deepcopy(row['after']))
   if c['type']=='DirectionalLight':assert 0<=c['data']['sceneDirectScale']<=1,'DirectionalLight.sceneDirectScale must remain within [0,1]'
 if a.entities:
  new=read(a.entities);assert not {e['id'] for e in new}&{e['id'] for e in scene['entities']};scene['entities'].extend(new)
 runtime={};delta=[]
 if a.candidate:
  candidate=a.candidate.resolve(strict=True);assert W/'.scratch' in candidate.parents
  delta=read(candidate/'renderer_delta.json')
  for row in delta:
   c=next(c for e in scene['entities'] if e['id']==row['entity'] for c in e['components'] if c['id']==row['component'])
   assert c['type']=='ModelRenderer' and c['data']['model']['guid']==row['requireModel']
   assert all(c['data'].get(k)==v for k,v in row['before'].items());c['data'].update(copy.deepcopy(row['after']))
  if (candidate/'new_entities.json').is_file():
   new=read(candidate/'new_entities.json');assert not {e['id'] for e in new}&{e['id'] for e in scene['entities']};scene['entities'].extend(new)
  for k,h in read(candidate/'runtime_manifest.json').items():
   assert k.startswith('Assets/') and '..' not in Path(k).parts and not (S/k).exists(),k
   src=candidate/'Runtime'/k;assert sha(src)==h;runtime[k]=(src,h)
 trial=enc(scene);report={'date':datetime.now(timezone(timedelta(hours=8))).date().isoformat(),'type':'Isolated exterior native Preview','mainSceneSHA256':m['sceneSHA256'],'editorSHA256':a.editor_sha,'camera':a.camera,'fov':a.fov,'environment':read(a.environment) if a.environment else None,'entities':read(a.entities) if a.entities else [],'candidate':str(a.candidate) if a.candidate else None,'trialSHA256':hashlib.sha256(trial).hexdigest(),'frames':a.frames,'scope':'Fixed submitted exterior observer in Preview; same formal author scene except explicit environment/art delta and observer FOV. No actor/gameplay acceptance.'}
 report['componentDelta']=read(a.component_delta) if a.component_delta else []
 if not a.execute:print(json.dumps(report,ensure_ascii=False));return
 require_idle();out.mkdir(parents=True);(out/'runner.py.txt').write_bytes(Path(__file__).read_bytes());(out/'setup.json').write_bytes(enc(report));created=[];native=None
 try:
  for k,(src,h) in runtime.items():
   dst=S/k;dst.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(src,dst);created.append((dst,h))
  (S/'Scenes/LightGoesOn.json').write_bytes(trial)
  plan={'mode':'preview','giMode':'clipmapDDGI','endAfterAcceptedFrames':a.frames+4,'events':[],'captures':[{'afterAcceptedFrames':n,'display':True,'giViews':False} for n in (a.frames-64,a.frames)]}
  (out/'event_plan.json').write_bytes(enc(plan));env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')};env['FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE']=' '.join(map(str,a.camera))
  require_idle();subprocess.run([sys.executable,'-B',str(W/'ForestEngine/ForestEngine/Tools/Rendering/TransparencyCapture/RunNativeProfile.py'),'--editor',str(engine/'Release/ForestEditor.exe'),'--engine',str(engine),'--project',str(S),'--output',str(out/'native'),'--mode','editor','--timeout','360','--gi-event-plan',str(out/'event_plan.json')],cwd=W,env=env,check=True)
  native=read(out/'native/profile-validation.json');assert native['passed']
 finally:
  restored=sha(S/'Scenes/LightGoesOn.json')==hashlib.sha256(trial).hexdigest()
  if restored:(S/'Scenes/LightGoesOn.json').write_bytes(before)
  for dst,h in created:assert sha(dst)==h;dst.unlink()
  report.update(native=native,sourceRestored=restored,mainUnchanged=all(sha(M/k)==h for k,h in expected.items()))
  report['passed']=bool(native and native['passed'] and restored and report['mainUnchanged']);(out/'result.json').write_bytes(enc(report));assert restored and report['mainUnchanged'],'Unknown changes preserved'
 print(json.dumps({'passed':report['passed'],'output':str(out)}))
if __name__=='__main__':main()
