"""Scoped native Preview with reversible profile edit and existing capture APIs."""
from pathlib import Path
import argparse,copy,json,os,subprocess as sp,sys,time,traceback
sys.dont_write_bytecode=True
from audit import W,F,P,E,OWNER,sha,save
sys.path.insert(0,str(F/'Source/Tests/Fixtures/LightGoesOn/Shadow308'))
from guard308 import require_idle,inventory

def section(raw,key):
 text=raw.decode('utf-8-sig');start=text.index('"'+key+'"');start=text.index(':',start)+1
 while text[start].isspace():start+=1
 value,n=json.JSONDecoder().raw_decode(text[start:]);return text[start:start+n].encode(),value

def main():
 a=argparse.ArgumentParser();a.add_argument('--name',required=True);a.add_argument('--pose',required=True)
 a.add_argument('--shape',type=int,choices=(0,1,2));a.add_argument('--amount',type=float);a.add_argument('--length',type=float);a.add_argument('--stretch',type=float)
 a.add_argument('--attenuation',type=float)
 a.add_argument('--frames',type=int,default=360);a.add_argument('--profile',action='store_true');a.add_argument('--timeout',type=int,default=180)
 a.add_argument('--resolution',nargs=2,type=int);a.add_argument('--backend',choices=('Off','DLSS','FSR'));a.add_argument('--quality')
 a.add_argument('--hdr',action='store_true');a.add_argument('--indicator-on',action='store_true')
 args=a.parse_args();out=E/args.name;out.mkdir()
 require_idle();save(out/'processes_before.json',inventory())
 scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();block,profile=section(original,'postProcess');q=copy.deepcopy(profile)
 for value,key in ((args.shape,'shapeMode'),(args.amount,'shapeIntensity'),(args.length,'streakLength'),(args.stretch,'anamorphicStretch'),(args.attenuation,'streakAttenuation')):
  if value is not None:q['bloom'][key]=value
 if args.hdr:
  q['exposure'].update(enableAutoExposure=False,exposureCompensation=-5)
  q['bloom']['enable']=False;q['toneMapping']['type']=0
  for name in ('colorGrading','dof','motionBlur','chromaticAberration','vignette','filmGrain'):q[name]['enable']=False
  args.resolution=[1920,1080];args.backend='Off';args.quality='NativeAA'
 edited=json.dumps(q,ensure_ascii=False,indent=6).encode() if q!=profile else block
 assert original.count(block)==1;temporary=original.replace(block,edited,1)
 entityPatches=[]
 if args.indicator_on:
  for name in ('WarehouseSequence_SwitchIndicator','WarehouseSequence_SwitchIndicatorLens','Dusk_U01_RedSwitch_Glow'):
   text=temporary.decode('utf8');e=next(x for x in json.loads(text)['entities'] if x['name']==name)
   pos=text.index('"id": "'+e['id']+'"');pos=text.rfind('{',0,pos);_,length=json.JSONDecoder().raw_decode(text[pos:]);old=text[pos:pos+length].encode()
   for c in e['components']:
    if c['type']=='ModelRenderer':c['enabled']=True
    if c['type']=='PointLight':c['enabled']=True;c['data']['intensity']=0 if name=='Dusk_U01_RedSwitch_Glow' else .24
   new=json.dumps(e,ensure_ascii=False,indent=2).encode();assert temporary.count(old)==1;temporary=temporary.replace(old,new,1);entityPatches.append((old,new))
 B=W/'ForestEngine/.build/cmake-win/ForestEngine';exe=B/'Release/ForestEditor.exe'
 report=dict(date='2026-12-06',type='Native linear HDR calibration' if args.hdr else 'Native Preview scoped comparison',owner=OWNER,scene=sha(original),testScene=sha(temporary),profile=q,pose=args.pose,editor=sha(exe.read_bytes()),state='PREPARING',closed=True,indicatorLitDiagnostic=args.indicator_on)
 def publish():
  save(out/'run.json',report);save(E/'status.json',dict(owner=OWNER,state=report['state'],editorClosed=report['closed'],run=args.name,pid=report.get('pid'),scene=sha(original)))
 publish();save(out/'profile.json',q)
 env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
 env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE=args.pose,FORESTENGINE_AUTOCLOSE_SECONDS=str(args.timeout-15))
 data=out/'data';data.mkdir()
 if args.profile:
  env.update(FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(data),FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1',FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1')
 else:
  plan=dict(mode='preview',giMode='clipmapDDGI',endAfterAcceptedFrames=args.frames,events=[],captures=[dict(afterAcceptedFrames=args.frames-8,display=True,giViews=False)])
  save(data/'event_plan.json',plan);env.update(FORESTENGINE_AUTOMATION_GI_EVENT_PLAN=str(data/'event_plan.json'),FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT=str(data))
 settings=P/'ProjectSettings/RenderSettings.json';settingsRaw=settings.read_bytes();settingsDoc=json.loads(settingsRaw);settingsTemp=settingsRaw
 if args.resolution:settingsDoc['outputResolution']=dict(width=args.resolution[0],height=args.resolution[1])
 if args.backend:settingsDoc['upscaler']['backend']=args.backend
 if args.quality:settingsDoc['upscaler']['quality']=args.quality
 if args.resolution or args.backend or args.quality:settingsTemp=(json.dumps(settingsDoc,indent=2)+'\n').encode()
 report['renderSettings']=settingsDoc
 proc=None
 try:
  assert scene.read_bytes()==original
  if temporary!=original:scene.write_bytes(temporary)
  assert settings.read_bytes()==settingsRaw
  if settingsTemp!=settingsRaw:settings.write_bytes(settingsTemp)
  with (out/'editor.log').open('wb') as log:
   proc=sp.Popen([exe],cwd=B,env=env,stdout=log,stderr=sp.STDOUT,creationflags=sp.CREATE_NO_WINDOW)
   report.update(pid=proc.pid,state='NATIVE_RUNNING',closed=False);publish()
   proc.wait(args.timeout)
  report['exit']=proc.returncode
 except Exception:
  report['exception']=traceback.format_exc()
 finally:
  if proc and proc.poll() is None:proc.terminate();proc.wait(20);report['timeout']=True
  if settings.read_bytes()==settingsTemp:
   if settingsTemp!=settingsRaw:settings.write_bytes(settingsRaw)
  elif settingsTemp!=settingsRaw:report['settingsRestoreConflict']=True
  report['settingsRestored']=settings.read_bytes()==settingsRaw
  if scene.read_bytes()==temporary:
   if temporary!=original:scene.write_bytes(original)
  elif temporary!=original:
   now=scene.read_bytes()
   if now.count(edited)==1:now=now.replace(edited,block,1);report['concurrentFieldsPreserved']=True
   else:report['restoreConflict']=True
   for old,new in entityPatches:
    if now.count(new)==1:now=now.replace(new,old,1)
    else:report['entityRestoreConflict']=True
   scene.write_bytes(now)
  report.update(closed=True,state='REVIEW',sceneRestored=scene.read_bytes()==original)
  text=(out/'editor.log').read_text('utf8',errors='replace')
  report.update(normalShutdown='Engine shutdown complete' in text,errors=[line[:1500] for line in text.splitlines() if '[ERROR]' in line or 'VUID-' in line],displayCaptures=[str(x.relative_to(out)) for x in data.rglob('*.png')])
  publish();print(json.dumps({k:report[k] for k in ('closed','sceneRestored','normalShutdown','errors','displayCaptures')},ensure_ascii=False))
 return 0 if report.get('exit')==0 and report['normalShutdown'] and report['sceneRestored'] else 1
if __name__=='__main__':raise SystemExit(main())
