"""完成水渍/脚印后，只读勘察车轮印候选；不发布轮印资产或实体。"""
from pathlib import Path
import json,hashlib,importlib.util,sys,math
import numpy as np
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnSidewalkDecals_20261207'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 run=read(E/'Native11/run.json');assert run.get('routeFinished') and not run['errors'] and run['sceneRestored'];pub=read(E/'publication.json');assert sha(P/'Scenes/LightGoesOn.json')==pub['sceneSha256']
 before=sha(P/'Scenes/LightGoesOn.json');doc=read(P/'Scenes/LightGoesOn.json');by={e['id']:e for e in doc['entities']}
 spec=importlib.util.spec_from_file_location('wheel_plan_ground',P/'SourceAssets/Refinement/StreetAccumulation20261207/Ground/build.py');g=importlib.util.module_from_spec(spec);spec.loader.exec_module(g);idx=g.index();samplers=[]
 for e in doc['entities']:
  if e['name'] not in ['StreetRebuild/Ground/'+q for q in ['SlabA','SlabB','SlabC','SidewalkRepair','Joint']]:continue
  mr=next(c['data'] for c in e['components'] if c['type']=='ModelRenderer');v,f=g.load_obj(idx[mr['model']['guid']]);m=g.matrix(e,by);v=v@m[:3,:3].T+m[:3,3];samplers.append((e['name'],g.Sampler(v[f])))
 candidates=[]
 for side,centerZ in [('NearSidewalkRamp',2.0),('OppositeSidewalkRamp',10.10)]:
  for x in [18.40,19.90]:
   heights=[];points=[];gaps=0
   for px in np.linspace(x-.10,x+.10,7):
    for z in np.linspace(centerZ-.28,centerZ+.28,20):
     hs=[(name,s.at(float(px),float(z))) for name,s in samplers];hs=[q for q in hs if q[1] is not None]
     if not hs:gaps+=1;continue
     name,y=max(hs,key=lambda q:q[1]);heights.append((name,y));points.append([float(px),float(z),y])
   pts=np.asarray(points);plane=np.linalg.lstsq(np.c_[pts[:,0]-x,pts[:,1]-centerZ,np.ones(len(pts))],pts[:,2],rcond=None)[0];errors=np.abs((np.c_[pts[:,0]-x,pts[:,1]-centerZ,np.ones(len(pts))]@plane)-pts[:,2]);assert errors.max()<.006
   normal=np.array([-plane[0],1,-plane[1]]);normal/=np.linalg.norm(normal);long=np.array([0,-plane[1],-1]);long/=np.linalg.norm(long);cross=np.cross(long,normal);cross/=np.linalg.norm(cross)
   candidates.append({'area':side,'position':[x,float(plane[2])+.0008,centerZ],'halfExtents':[.28,.008,.11],'orientationBasis':{'localX_longitudinal':long.tolist(),'localY_projectionNormal':normal.tolist(),'localZ_transverse':cross.tolist()},'longAxis':'Follow the measured ramp towards the driveway/crossing','pavingSamples':len(heights),'jointGapSamples':gaps,'receiverYRange':[min(q[1] for q in heights),max(q[1] for q in heights)],'maximumPlaneFitErrorMetres':float(errors.max()),'receivers':sorted(set(q[0] for q in heights))})
 existing={}
 for p in (P/'Assets').rglob('*'):
  if p.is_file() and p.suffix.lower() in ['.jpg','.png','.tga']:existing.setdefault(sha(p),[]).append(p.relative_to(P).as_posix())
 root=W/'DemoHall2Project/Assets/Textures/Roads/TireTracks';sources=[]
 for suffix in ['BaseColor','Normal','Roughness','Opacity']:
  p=root/('Tire_Tracks_On_Mud_seymxkg_2K_'+suffix+'.jpg');h=sha(p);sources.append({'channel':suffix,'source':str(p),'sha256':h,'meta':read(Path(str(p)+'.meta')),'existingIdenticalRuntimeTextures':existing.get(h,[])})
 result={'date':'2026-12-07','type':'Read-only placement and source plan after water and footprint configuration','status':'PLANNED_NOT_INSTALLED','sceneSha256':before,'readyAfterNativeRun':'Native11','primaryUse':'Two faint pairs of short vehicle mud transfers, concentrated on the two sidewalk ramps as requested','wheelSpacingMetres':1.5,'candidates':candidates,'sources':sources,'sourceMaterial':str(W/'DemoHall2Project/Assets/Materials/Roads/TireTracksDecal.mat'),'composition':{'effect':'Thin mud/rubber transfer on the existing sloped paving; projection normal follows the measured ramp','opacityRange':[.18,.28],'normalWeightMaximum':.10,'roughness':.6,'sortPriority':21,'variation':'Different missing sections and edge fade; crop the scan at true tread scale rather than compressing its full length into a short mark','noMainRoadProjection':True},'secondaryCandidate':'Only if a later review needs it: a few much narrower handtruck wheel smears near the existing cart, with its actual wheel spacing measured separately.','newSceneEntities':0,'newRuntimeAssets':0,'mainRoadChanges':False,'futureValidation':'Confirm vehicle width and gate-wing clearance, then native ordinary walk/oblique review and current-surface projection audit after placement. Candidate geometry is not visual acceptance.'}
 assert sha(P/'Scenes/LightGoesOn.json')==before;(E/'wheel_trace_plan.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n','utf-8');print(json.dumps({'status':result['status'],'candidates':len(candidates),'wheelSpacingMetres':1.5}))
if __name__=='__main__':main()
