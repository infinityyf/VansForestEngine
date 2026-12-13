"""只读差量与真实接收三角审计；不以参数代替可见性。"""
from pathlib import Path
import json,hashlib,importlib.util,sys,math
import numpy as np
from PIL import Image
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnFootprintWheelVisibility_20261207'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 baseline=read(E/'baseline.json');pub=read(E/'publication.json');before=read(E/'scene_before.json');scene=P/'Scenes/LightGoesOn.json';assert sha(scene)==pub['sceneSha256'];doc=read(scene);old={e['id']:e for e in before['entities']};new={e['id']:e for e in doc['entities']};changed=[i for i in old if old[i]!=new.get(i)];added=list(new.keys()-old.keys());removed=list(old.keys()-new.keys());footIds={r['entityId'] for r in pub['changedFootprints']};wheelIds={r['entityId'] for r in pub['newWheelTraces']}
 assert set(changed)==footIds and set(added)==wheelIds and not removed
 assert {k:v for k,v in before.items() if k!='entities'}=={k:v for k,v in doc.items() if k!='entities'}
 for i in footIds:assert [c for c in old[i]['components'] if c['type']!='Transform']==[c for c in new[i]['components'] if c['type']!='Transform']
 for i in wheelIds:
  assert sorted(c['type'] for c in new[i]['components'])==['ModelRenderer','Transform'];assert next(c['data'] for c in new[i]['components'] if c['type']=='ModelRenderer')['renderType']=='decal'
 current={p.relative_to(P).as_posix():sha(p) for root in ['Assets','Scripts','Scenes','ProjectSettings'] for p in (P/root).rglob('*') if p.is_file()};current['ForestProject.json']=sha(P/'ForestProject.json');bf=baseline['files'];fc=[k for k in bf if current.get(k)!=bf[k]];nf=sorted(current.keys()-bf.keys());allowed=['Scenes/LightGoesOn.json']+[r['material'] for r in pub['changedFootprints']]+['Assets/Slice/SidewalkDecals20261207/'+f'MudTransfer{i:02d}_{c}.png' for i in range(1,9) for c in ['Color','Coverage']]
 assert sorted(fc)==sorted(allowed),(fc,allowed);assert all(k.startswith('Assets/Slice/SidewalkTraceReadability20261207/') for k in nf)
 spec=importlib.util.spec_from_file_location('wheel_receivers',P/'SourceAssets/Refinement/StreetAccumulation20261207/Ground/build.py');g=importlib.util.module_from_spec(spec);spec.loader.exec_module(g);idx=g.index();samplers=[]
 for e in doc['entities']:
  if e['name'] not in ['StreetRebuild/Ground/'+q for q in ['SlabA','SlabB','SlabC','SidewalkRepair','Joint','YardSoil']]:continue
  mr=next(c['data'] for c in e['components'] if c['type']=='ModelRenderer');v,faces=g.load_obj(idx[mr['model']['guid']]);m=g.matrix(e,new);v=v@m[:3,:3].T+m[:3,3];samplers.append((e['name'],g.Sampler(v[faces])))
 textureIdx={read(p)['guid']:Path(str(p)[:-5]) for p in (P/'Assets/Slice/SidewalkTraceReadability20261207').glob('*.png.meta')};rows=[]
 for r in pub['newWheelTraces']:
  e=new[r['entityId']];m=g.matrix(e,new);hx,hy,hz=r['halfExtents'];rot=m[:3,:3]@np.diag([1/hx,1/hy,1/hz]);pos=np.array(r['position']);mask=np.asarray(Image.open(textureIdx[read(P/r['material'])['textures']['coverage']['guid']]).convert('RGB')).max(axis=2)/255;hits=[];gaps=0
  corners=np.array([pos+rot@np.array([x*hx,y*hy,z*hz]) for x in [-1,1] for y in [-1,1] for z in [-1,1]]);zb=[float(corners[:,2].min()),float(corners[:,2].max())]
  band=[12.8,13.4] if r['location']=='existing_yard_soil' else ([9.8,12.65] if pos[2]>6 else [0,2.4]);assert band[0]<=zb[0] and zb[1]<=band[1],(r['name'],zb,band)
  for u in np.linspace(.01,.99,39):
   for v in np.linspace(.01,.99,27):
    if mask[round(v*(mask.shape[0]-1)),round(u*(mask.shape[1]-1))]<.10:continue
    p=pos+rot@np.array([(2*u-1)*hx,0,(2*v-1)*hz]);hs=[(name,q.at(float(p[0]),float(p[2]))) for name,q in samplers];hs=[a for a in hs if a[1] is not None]
    if not hs:gaps+=1;continue
    name,y=max(hs,key=lambda a:a[1]);point=np.array([p[0],y,p[2]]);distance=float(np.dot(point-pos,rot[:,1]));assert abs(distance)<=hy+1e-6,(r['name'],p.tolist(),y,distance);hits.append((name,y,distance))
  assert hits and gaps/(gaps+len(hits))<.36,(r['name'],gaps,len(hits));rows.append({'name':r['name'],'kind':r['kind'],'location':r['location'],'receiverSamples':len(hits),'originalJointGapSamples':gaps,'receiverNames':sorted(set(h[0] for h in hits)),'maxAbsoluteNormalDistance':max(abs(h[2]) for h in hits),'wholeProjectorZBounds':zb,'noMainRoadProjection':True})
 out={'date':'2026-12-07','status':'PASS_SCOPED_SOURCE_ONLY_VISIBILITY_REQUIRES_NATIVE','baselineSceneSha256':baseline['sceneSha256'],'sceneSha256':pub['sceneSha256'],'baselineEntities':len(old),'entities':len(new),'changedFootprintEntities':changed,'newWheelEntities':added,'allOtherEntitiesExact':len(old)-len(changed),'allSceneSettingsAndOriginalPhysicsUnchanged':True,'mainRoadWaterAndAllExistingPuddlesUnchanged':True,'controllerOpeningAndBothClipsUnchanged':True,'changedOriginalAuthorFiles':fc,'newAuthorFiles':nf,'unchangedOriginalAuthorFiles':len(bf)-len(fc),'actualReceivers':rows,'temporaryProjectDriverAbsent':not(P/'Scripts/_StreetDetailNative.lua').exists()}
 assert out['temporaryProjectDriverAbsent'];(E/'scope_audit.json').write_text(json.dumps(out,ensure_ascii=False,indent=2)+'\n','utf-8');print(json.dumps({'status':out['status'],'entities':len(new),'changedFootprints':len(changed),'wheelTraces':len(added),'unchangedFiles':len(bf)-len(fc)}))
if __name__=='__main__':main()
