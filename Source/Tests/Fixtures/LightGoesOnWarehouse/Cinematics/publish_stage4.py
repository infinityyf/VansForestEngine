"""CAS-guarded authorized C publication. Explicit --apply; never launches/builds."""
from pathlib import Path
import argparse,copy,hashlib,json,subprocess
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=W/'ForestEngine/ForestEngine';R=P/'SourceAssets/WarehouseSequence_20261205';C=R/'Candidate';E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Cinematics'
a=argparse.ArgumentParser();a.add_argument('--apply',action='store_true');args=a.parse_args()
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
lease=read(E.parent/'coordination.json')['editorLease'];assert lease['ownerThreadId']=='01a2465e-0347-7d81-a835-5d4f31b9f149'and'Stage4' in lease['scope']
engine=read(C/'Bridges/manifest.json');project=read(C/'Bridges/project_manifest.json');pub=read(C/'PublicationMap.json');delta=read(C/'SceneDelta.json')
before={}
for root,items in [(S,engine['files']),(P,project['files'])]:
 for x in items:
  p=root/x['path'];assert sha(p)==x['beforeSha256'],p;before[str(p)]=sha(p)
freeze=read(E.parent/'stage3_interim_freeze.json')
for relative,digest in freeze['files'].items():assert sha(P/relative)==digest,relative
scenePath=P/'Scenes/LightGoesOn.json';original=read(scenePath);scene=copy.deepcopy(original);assert sha(scenePath)==delta['baselineSceneSHA256']
entities={e['id']:e for e in scene['entities']};modified=set()
for x in read(P/'SourceAssets/WarehouseEnemy_20261205/scene-guid-field-patch.json')['patches']:
 e=entities[x['entityGuid']];c=next(c for c in e['components']if c['id']==x['componentGuid'])
 assert e['parent']==x['parent']['expected']and c['data']==x['componentData']['expected']
 e['parent']=x['parent']['value'];c['data']=x['componentData']['value'];modified.add(e['id'])
x=read(P/'SourceAssets/WarehouseEnemy_20261205/locomotion-scene-patch.json');e=entities[x['entityGuid']]
assert all(c['id']!=x['component']['id']for c in e['components']);e['components'].append(x['component']);modified.add(e['id'])
b=read(P/'SourceAssets/WarehouseInteraction_20261205/scene_patch.json')
for check in b.get('preconditions',[]):
 e=entities[check['entityGuid']];c=next(c for c in e['components']if c['id']==check['componentGuid']);assert c['data']==check['expectedData'],check
for x in b['operations']:
 assert x['op']=='appendComponent';e=entities[x['entityGuid']]
 assert all(c['id']!=x['expectedComponentAbsent']for c in e['components']);e['components'].append(x['value']);modified.add(e['id'])
for x in delta['operations']:
 assert x['op']=='appendEntity'and x['expectedEntityAbsent']not in entities;scene['entities'].append(x['value'])
for e in original['entities']:
 if e['id']not in modified:assert entities[e['id']]==e
assert scene['settings']==original['settings']
for x in pub['files']:
 src,dst=Path(x['source']),Path(x['destination']);assert sha(src)==x['sha256']and not dst.exists(),dst
 before[str(dst)]=None
before[str(scenePath)]=sha(scenePath)
launcher=P/'Tools/OpenEditor.ps1';text=launcher.read_text('utf-8-sig');before[str(launcher)]=sha(launcher)
old='D:/WorkSpace/ForestEngine/RuntimeSnapshots/RendererClipmapGI_20261205/Release/ForestEditor.exe';new='D:/WorkSpace/ForestEngine/ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe';assert text.count(old)==1
report=dict(date='2026-12-05',status='PLAN_VALIDATED',before=before,entitiesBefore=len(original['entities']),entitiesAfter=len(scene['entities']),existingModifiedEntityGuids=sorted(modified),newEntities=len(delta['operations']),BFreezeMatched=True,configChanged=False)
if args.apply:
 subprocess.run(['git','-c','safe.directory='+str(S),'-C',str(S),'apply',engine['patch']],check=True)
 for patch in pub['patches'][1:]:subprocess.run(['git','apply','--no-index',patch],cwd=P,check=True)
 for x in pub['files']:
  dst=Path(x['destination']);dst.parent.mkdir(parents=True,exist_ok=True);dst.write_bytes(Path(x['source']).read_bytes())
 scenePath.write_text(json.dumps(scene,ensure_ascii=False,indent=2)+'\n','utf-8')
 launcher.write_text(text.replace(old,new),'utf-8')
 report['after']={p:sha(Path(p))for p in before};report['status']='APPLIED_NOT_NATIVE_ACCEPTED'
 (E/'stage4_publication.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n','utf-8')
 print(json.dumps({k:v for k,v in report.items()if k not in ['before','after']}))
else:print(json.dumps({k:v for k,v in report.items()if k!='before'}))
