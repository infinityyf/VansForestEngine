"""One-shot, SHA-guarded publication of the reviewed Street344 paint packet."""
import hashlib,json,shutil,sys
from pathlib import Path
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');M=W/'LightGoesOnSliceDemoProject'
P=W/'.scratch/StreetSurface344/Paint';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetContinuity344_20261205'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,x):p.write_text(json.dumps(x,ensure_ascii=False,indent=2)+'\n','utf8')
scene=M/'Scenes/LightGoesOn.json';before=sha(scene)
assert before=='29a04d8b3596503bc88175d43201f9b9be28671d4b888e9c09cb2f17828c8085'
runtime=read(P/'runtime_manifest.json');source=read(P/'source_manifest.json')
assert all(sha(P/'Runtime'/k)==v and not (M/k).exists() for k,v in runtime.items())
assert all(sha(P/'Source'/k)==v for k,v in source.items())
s=read(scene);ids={e['id'] for e in s['entities']}
for d in read(P/'enabled_delta.json'):
 e=next(e for e in s['entities'] if e['id']==d['entity'])
 c=next(c for c in e['components'] if c['id']==d['component'])
 assert c['type']=='ModelRenderer' and c.get('enabled',True)==d['before']
 c['enabled']=d['after']
added=read(P/'new_entities.json');assert all(e['id'] not in ids for e in added)
s['entities']+=added
shutil.copyfile(scene,E/'before-paint-scene.json')
for k,v in runtime.items():
 dst=M/k;dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(P/'Runtime'/k,dst);assert sha(dst)==v
dst=M/'SourceAssets/Refinement/StreetPaint344';assert not dst.exists()
shutil.copytree(P/'Source',dst/'Source')
for f in P.glob('*.json'):shutil.copyfile(f,dst/f.name)
save(scene,s)
manifest=read(E/'manifest.json');manifest['sceneSHA256']=sha(scene)
manifest['files'] += [{'path':k,'sha256':v} for k,v in runtime.items()]
manifest['status']='PUBLISHED_NATIVE_PENDING';save(E/'manifest.json',manifest)
result={'date':'2026-12-05','status':'PUBLISHED_NATIVE_PENDING','beforeSceneSHA256':before,'sceneSHA256':sha(scene),'newRuntimeFiles':runtime,'sourceFiles':source,'disabledRenderer':read(P/'enabled_delta.json'),'newEntity':added[0]['id'],'unchangedCenterlineZ':6.0,'roadPaintOffsetMeters':.00085,'scope':'Weathered paint only; no centerline movement, no indoor paper faces removed, no engine or lighting changes.'}
save(E/'paint-publication.json',result);print(json.dumps(result))
