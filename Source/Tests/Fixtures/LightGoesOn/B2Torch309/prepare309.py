"""309只读工程预检并导出精确字段候选；从不安装/改写输入工程。"""
from pathlib import Path
import argparse,json,hashlib,copy
ROOT=Path(__file__).resolve().parent
A='38dbe7af-653a-4aeb-bfa7-1ca72e2b972c';AT='efd562d8-7bad-49eb-b183-122c98d195dd'
C='44feb45a-62f0-5138-b6c1-358749e35238';CF='c62f5a3e-f84d-4114-83e0-7781c95b9ba7'
Q='acacc446-c398-56b5-b80d-9b81c8da0ef4';QC='8c71b5ac-5a98-5364-9e62-37be1c3b2e21'
def load(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--project',type=Path,required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--route',choices=['outside','receipt'],required=True);p.add_argument('--state',choices=['off','on'],required=True);a=p.parse_args();project=a.project.resolve();out=a.output.resolve()
 assert project not in out.parents and out!=project,'output must not be inside input project'
 assert not out.exists(),'output must be new; preserve old evidence'
 scene=project/'Scenes/LightGoesOn.json';raw=scene.read_bytes();s=load(scene);by={e['id']:e for e in s['entities']};errors=[]
 def component(g,c):return next(x for x in by[g]['components']if x['id']==c)
 deps=[]
 for rel,want in load(ROOT/'expected_dependencies.json').items():
  p=project/rel;got=sha(p)if p.is_file()else None;deps.append(dict(path=rel,expected=want,actual=got,passSHA=got==want))
  if got!=want:errors.append('dependency:'+rel)
 route=next(r for r in load(ROOT/'routes309.json')['routes']if r['id']==a.route);changes=[]
 def change(g,c,path,new):
  comp=component(g,c);old=comp
  for k in path:old=old[k]
  if old!=new:changes.append(dict(entityGuid=g,entityName=by[g]['name'],componentGuid=c,componentType=comp['type'],fieldPath=path,old=copy.deepcopy(old),new=new))
 at=component(A,AT);assert at['data']['rotation']==[-.5,.5,.5,.5]and at['data']['scale']==[.01,.01,.01]
 change(A,AT,['data','position'],route['player']);change(C,CF,['data','fields','yaw'],route['controlYaw']);change(C,CF,['data','fields','pitch'],route['controlPitch'])
 assert Q in by,'Stage must contain isolated existing QA175 entity; do not install this into Main'
 fields=dict(poseOnly=True,b2Route=a.route,b2TorchOn=a.state=='on',b2ExpectedX=route['player'][0],b2ExpectedY=route['player'][1],b2ExpectedZ=route['player'][2],b2TargetX=route['target'][0],b2TargetY=route['target'][1],b2TargetZ=route['target'][2])
 change(Q,QC,['data','path'],'Scripts/b2_torch309.lua');change(Q,QC,['data','fields'],fields);change(Q,QC,['enabled'],True)
 competing=[];bootstrap=[]
 for e in s['entities']:
  for c in e['components']:
   if c['type']!='Script':continue
   d=c['data'];name=Path(d['path']).name
   if name in ['hand_bootstrap291.lua','palm_performance.lua']:bootstrap.append(dict(entity=e['id'],component=c['id'],enabled=c.get('enabled',True),path=d['path']))
   if c['id']!=QC and d.get('entry')=='Driver'and c.get('enabled',True):
    if e['name'].startswith('QA')and(name.startswith('hand_motion')or name.startswith('_torch')or name.startswith('reference_aim')):change(e['id'],c['id'],['enabled'],False);competing.append(dict(entity=e['name'],component=c['id'],path=d['path']))
    else:errors.append('unreviewed enabled Driver:'+e['name']+':'+d['path'])
 if not any(x['enabled']for x in bootstrap):errors.append('missing existing gameplay startup owner: palm_performance or isolated bootstrap291')
 if sum(x['enabled']for x in bootstrap)>1:errors.append('two gameplay startup owners enabled; keep one existing Stage startup path')
 runtime=[]
 for source,dest in [(ROOT/'Runtime/Scripts/b2_torch309.lua','Scripts/b2_torch309.lua'),(ROOT/'Inputs/Scripts/_torch175.lua','Scripts/_torch175.lua'),(ROOT/'Inputs/Scripts/_torch160.lua','Scripts/_torch160.lua')]:
  p=project/dest;runtime.append(dict(source=str(source),path=dest,oldSHA256=sha(p)if p.exists()else None,newSHA256=sha(source),requiresCopy=not p.exists()or sha(p)!=sha(source)))
 assert scene.read_bytes()==raw,'input Scene changed concurrently; repeat preflight'
 result=dict(date='2026-12-04',status='READY_NOT_APPLIED'if not errors else'NOT_READY',scope='Two independent legal start fixtures; no continuous traversal or native image acceptance',project=str(project),sceneSHA256=hashlib.sha256(raw).hexdigest(),mainSourceBaseline='be02181096eaaca8759e6b094db53fc6b48b0d5d12c0de8ef6b2cf6e2c21ba2c',route=a.route,state=a.state,changes=changes,runtime=runtime,dependencies=deps,disabledOtherInputDrivers=competing,existingGameplayStartupOwner=bootstrap,observer=dict(position=route['observer'],rotation=route['observerRotation'],envAUTOPLAY_CAMERA_POSE=route['observerPose'],cameraOverrideDoesNotProduceAimTarget=True),expectedCameraMath={k:route[k]for k in ['predictedC','predictedF','predictedT']},lighting='Use current slice_lighting/ApplyLightingProfile same source dusk; no point-intensity event override',errors=errors,installed=False)
 out.mkdir(parents=True);save(out/'scene_delta.json',result);print(json.dumps(dict(status=result['status'],sceneSHA256=result['sceneSHA256'],changes=len(changes),runtimeCopies=sum(x['requiresCopy']for x in runtime),errors=errors,output=str(out)),ensure_ascii=False))
 if errors:raise SystemExit(2)
if __name__=='__main__':main()
