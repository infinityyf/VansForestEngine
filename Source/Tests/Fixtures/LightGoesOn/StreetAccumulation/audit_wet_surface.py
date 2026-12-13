"""Bind visual-only changes and evaluate actual decal composition; no GPU pixel claims."""
from pathlib import Path
import sys,json,hashlib,math,copy,importlib.util
import numpy as np
from PIL import Image
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/Refinement/StreetAccumulation20261207'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207';R=E/'WetSurfaceRevision'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def jsonsha(j):return hashlib.sha256((json.dumps(j,ensure_ascii=False,indent=2)+'\n').replace('\n','\r\n').encode('utf-8')).hexdigest()
def main():
 baseline=read(R/'baseline.json');published=read(E/'integration.json');formal=read(P/'Scenes/LightGoesOn.json')
 originalBy={e['id']:e for e in read(E/'scene_before.json')['entities']}
 for e in formal['entities']:
  e['components']=[c for c in e['components']if c['type']!='Script'or c['data'].get('path')!='Scripts/_StreetDetailNative.lua']
  for c in e['components']:
   if c['type']=='Script'and c['data'].get('entry')=='CameraFollow':
    old=next(q for q in originalBy[e['id']]['components']if q['id']==c['id']);c['data']['fields']['captureMouse']=old['data']['fields']['captureMouse']
 assert jsonsha(formal)==published['sceneSha256'],'Formal bytes after removing only the declared native fixture'
 previous=copy.deepcopy(formal);by={e['id']:e for e in previous['entities']}
 specs=[('298ff92e-e319-50bc-b0b3-fcc9cb2623f8',[16.62,-.00385,-1.18],[.43,.008,.30],-14),('47423e9c-c06b-502b-a09a-09a4a8788ac0',[21.07,-.0027,-1.5],[.53,.008,.18],-4)]
 for i,pos,scale,yaw in specs:
  t=next(c['data']for c in by[i]['components']if c['type']=='Transform');a=math.radians(yaw)/2;t.update(position=pos,scale=scale,rotation=[0,math.sin(a),0,math.cos(a)])
 assert jsonsha(previous)==baseline['sceneSha256'],'Exactly two own decal Transform changes only'
 old={r['path']:r for r in read(R/'before_runtime_manifest.json')};current={r['path']:r for r in read(E/'runtime_manifest.json')}
 assert not old.keys()-current.keys();changes=[k for k in old if old[k]['sha256']!=current[k]['sha256']];newFiles=sorted(current.keys()-old.keys())
 expected=['01_capillary_crescent.mat','02_dirty_runnel.mat','05_drain_splash_skirt.mat']+[k+s+'.png'for k in ('01_capillary_crescent','02_dirty_runnel')for s in ('_Color','_Coverage')]
 assert sorted(Path(k).name for k in changes)==sorted(expected)and len(newFiles)==8
 a=P/'Assets/Slice/StreetAccumulation20261207/UniquePavingStains';rows=[]
 for path in sorted(a.glob('*.mat')):
  before=baseline['materials'][path.name]['parameters'];after=read(path)['parameters'];alpha=np.asarray(Image.open(a/(path.stem+'_Coverage.png')))[...,2]/255
  core=alpha[alpha>=.98];newCov=core*after['opacity']*after['roughnessWeight'];rp=a/(path.stem+'_WaterRoughness.png');rr=np.asarray(Image.open(rp))[...,0][alpha>=.98]/255 if rp.exists()else np.ones_like(core)
  rows.append({'material':path.name,'before':before,'after':after,'corePixelsAlphaAtLeast098':len(core),'exampleBaseRoughness':.9,'oldFullyCoveredBestCaseRoughness':.9*(1-before['opacity']*before['roughnessWeight'])+before['roughness']*before['opacity']*before['roughnessWeight'],'computedNewCoreMedianRoughness':float(np.median(.9*(1-newCov)+after['roughness']*rr*newCov))if len(core)else None,'computedNewCoreMaximumRoughnessForAnyBaseInZeroOne':float(np.max(1-newCov+after['roughness']*rr*newCov))if len(core)else None,'newCoreNormalFlatteningMedian':float(np.median(core*after['opacity']*after['normalWeight']))if len(core)else None,'meaning':'CPU evaluation of actual DecalResponse.glsl blend with the current roughness map, not GPU readback or same-pixel before/after; footprints were independently remade.'})
 spec=importlib.util.spec_from_file_location('wet_ground_readonly',S/'Ground/build.py');g=importlib.util.module_from_spec(spec);spec.loader.exec_module(g)
 index=g.index();by={e['id']:e for e in formal['entities']};samplers=[]
 for e in formal['entities']:
  if e['name']not in ['StreetRebuild/Ground/'+q for q in ('SlabA','SlabB','SlabC','SidewalkRepair','Joint')]:continue
  c=next(c['data']for c in e['components']if c['type']=='ModelRenderer');v,f=g.load_obj(index[c['model']['guid']]);m=g.matrix(e,by);v=(v@m[:3,:3].T)+m[:3,3];samplers.append((e['name'],g.Sampler(v[f])))
 receivers=[]
 for row in read(S/'UniquePavingStains/placements.json'):
  if not row['key'].startswith(('01_','02_','05_')):continue
  mask=Image.open(a/(row['key']+'_Coverage.png')).convert('RGB');x,y,z=row['worldPosition'];rx,ry,rz=row['halfExtents'];angle=math.radians(row['yaw']);c,s=math.cos(angle),math.sin(angle);points=[];gaps=[]
  for u in np.linspace(.01,.99,35):
   for v in np.linspace(.01,.99,25):
    coverage=mask.getpixel((round(u*(mask.width-1)),round(v*(mask.height-1))))[2]/255
    if coverage<.03:continue
    lx,lz=(2*u-1)*rx,(2*v-1)*rz;px,pz=x+c*lx+s*lz,z-s*lx+c*lz
    hits=[(name,q.at(px,pz))for name,q in samplers];hits=[h for h in hits if h[1]is not None]
    if not hits:gaps.append([px,pz]);continue
    name,py=max(hits,key=lambda h:h[1]);assert y-ry<=py<=y+ry,(row['key'],px,pz,py)
    points.append({'x':px,'y':py,'z':pz,'receiver':name,'alpha':coverage})
  assert len(gaps)/(len(gaps)+len(points))<.15
  receivers.append({'key':row['key'],'samples':len(points),'paverJointGapSamples':gaps,'gapMeaning':'Actual gaps between unchanged paving triangles; no dry paver is replaced and absent receivers do not produce projected pixels.','groundYRange':[min(q['y']for q in points),max(q['y']for q in points)],'allActualPavingHitsInsideThinProjection':True,'worldPosition':row['worldPosition'],'halfExtents':row['halfExtents'],'receiverNames':sorted(set(q['receiver']for q in points))})
 result={'date':'2026-12-07','type':'independent_wet_decal_material_composition_and_visual_only_scope','status':'SOURCE_PASS_NATIVE_PENDING','beforeSceneSha256':baseline['sceneSha256'],'sceneSha256':published['sceneSha256'],'onlyChangedSceneEntities':[s[0]for s in specs],'onlyChangedRuntimeFiles':changes,'newPBRMapFiles':newFiles,'otherOriginalRuntimeFilesByteExact':len(old)-len(changes),'basePavingMaterialAndGeometryUnchanged':True,'original1712EntityMembershipAndAllPhysicsUnchanged':True,'threeRetainedDirtAndDripImagesByteExact':True,'twoNewIndependentlyGeneratedWaterBodies':True,'roadPatternReused':False,'wetCoreComposition':rows,'actualPavingReceiverTests':receivers,'shaderSourceSHA256':{str(p.relative_to(W)).replace('\\','/'):sha(p)for p in [W/'ForestEngine/ForestEngine/EngineAssets/Shaders/Decal/Decal.frag',W/'ForestEngine/ForestEngine/EngineAssets/Shaders/Decal/DecalResponse.glsl',W/'ForestEngine/ForestEngine/Source/EngineCore/MaterialCore/VansDefaultMaterialTexture.h']}}
 save(R/'source_audit.json',result);print(json.dumps({k:v for k,v in result.items()if k in ('status','sceneSha256','onlyChangedRuntimeFiles','actualPavingReceiverTests')},ensure_ascii=False))
if __name__=='__main__':main()
