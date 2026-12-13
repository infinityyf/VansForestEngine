"""Audit only the continuous wheel revision against the actual latest baseline."""
from pathlib import Path
import hashlib,json,sys,importlib.util
import numpy as np
from PIL import Image
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnWheelErosion_20261208'
read=lambda p:json.loads(p.read_text('utf-8-sig'));sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
digest=lambda j:hashlib.sha256(json.dumps(j,ensure_ascii=False,sort_keys=True).encode()).hexdigest()
base=read(E/'baseline.json');pub=read(E/'publication.json');scene=P/'Scenes/LightGoesOn.json';assert sha(scene)==pub['sceneSha256'];doc=read(scene);entities={e['id']:e for e in doc['entities']};assert entities.keys()==base['entityDigests'].keys();assert len(entities)==base['entities']
changed=[e['name']for i,e in entities.items()if digest(e)!=base['entityDigests'][i]['sha256']];assert sorted(changed)==sorted(r['name']for r in pub['changedEntities'])
for r in pub['changedEntities']:
 assert entities[r['after']['id']]==r['after'];a,b=r['before'],r['after'];assert [c for c in a['components']if c['type']!='Transform']==[c for c in b['components']if c['type']!='Transform']
assert digest({k:v for k,v in doc.items()if k!='entities'})==base['sceneHeaderDigest']
current={p.relative_to(P).as_posix():sha(p)for root in ['Assets','Scripts','Scenes','ProjectSettings']for p in(P/root).rglob('*')if p.is_file()}|{'ForestProject.json':sha(P/'ForestProject.json')}
b=base['files'];added=sorted(current.keys()-b.keys());removed=sorted(b.keys()-current.keys());modified=sorted(k for k in b.keys()&current.keys()if b[k]!=current[k]);assert not added and not removed;assert modified==sorted(pub['changedRuntimeFiles']+['Scenes/LightGoesOn.json']);assert all(current[k]==v for k,v in pub['runtimeFiles'].items())
feet=read(E.parent/'LightGoesOnVehiclePassages_20261207/footprint_aspect_revision.json');previous=read(E.parent/'LightGoesOnVehiclePassages_20261207/publication.json')
for r in previous['footprintAspectChanges']:
 t=next(c['data']for c in entities[r['entityId']]['components']if c['type']=='Transform');assert t==r['after'];width,height=r['sourcePixelSize'];assert abs((2*t['scale'][0]/width)/(2*t['scale'][2]/height)-1)<1e-8
assert len(previous['footprintAspectChanges'])==12
sp=importlib.util.spec_from_file_location('curve_ground',P/'SourceAssets/Refinement/StreetAccumulation20261207/Ground/build.py');g=importlib.util.module_from_spec(sp);sp.loader.exec_module(g);receivers=[]
for e in entities.values():
 if not e['name'].startswith('SidewalkVehiclePassages/'):continue
 m=g.matrix(e,entities);corners=np.array([(m@np.array([x,y,z,1]))[:3]for x in [-1,1]for y in [-1,1]for z in [-1,1]]);bounds=[corners.min(axis=0).tolist(),corners.max(axis=0).tolist()];near='/Near'in e['name'];lo,hi=(0,2.4)if near else(9.6,13.4);assert bounds[0][2]>=lo and bounds[1][2]<=hi,(e['name'],bounds);receivers.append({'name':e['name'],'wholeProjectorWorldBounds':bounds,'roadAndFenceOutside':True})
for k in pub['runtimeFiles']:
 if not k.endswith('.png'):continue
 p=P/k;a=np.asarray(Image.open(p));assert a.shape[2]==4 and np.all(a[:,:,3]==255);settings=read(Path(str(p)+'.meta'))['settings'];suffix=p.stem.split('_')[-1];assert settings['colorSpace']==('srgb'if suffix=='Color'else'linear');assert settings['normalMap']==(suffix=='Normal')
 if suffix=='Normal':n=a[:,:,:3]/127.5-1;assert np.percentile(abs(np.linalg.norm(n,axis=2)-1),99)<.015
assert not list((P/'Scripts').glob('_StreetDetailNative*'))
assert read(E/'route_erosion_checks.json')['status']=='PASS_OBLIQUE_CONTINUOUS_STEERING_AND_GRADUAL_TERMINALS';assert read(E/'transfer_causality.json')['status']=='PASS_SOURCE_TO_TRAIL_CARRY_PROPERTIES';assert not any(r['possibleStaticBoundsIntersections']for r in read(E/'clearance.json')['routes'])
j={'date':'2026-12-08','status':'PASS_ERODED_OBLIQUE_CURVES_AND_PRESERVED_SCOPE_NATIVE_ART_SEPARATE','baselineSceneSha256':base['sceneSha256'],'sceneSha256':sha(scene),'entities':len(entities),'changedWheelReceiverTransforms':changed,'otherEntitiesExact':len(entities)-len(changed),'footprintTransformsAndAllFootprintAssetsExact':True,'retainedCorrectedIsotropicFootprints':12,'modifiedFiles':modified,'addedFiles':added,'removedFiles':removed,'unchangedOriginalAuthorFiles':len(b)-len(modified),'roadPuddlesPavingGeometryLightingControllerOpeningWarehouseAndAnimationExact':True,'sourceFedWaterAndMudCarryVerified':True,'bodySweepsClearOriginalStaticTriangles':True,'receiverBounds':receivers,'temporaryDriverAbsent':True};(E/'scope_audit.json').write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8');print(json.dumps({k:v for k,v in j.items()if not isinstance(v,list)},ensure_ascii=False))
