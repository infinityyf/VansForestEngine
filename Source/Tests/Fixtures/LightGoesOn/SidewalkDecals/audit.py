"""正式场景与资产差量、人行道真实三角面接收范围审计。"""
from pathlib import Path
import json,hashlib,math,importlib.util,sys,copy
import numpy as np
from PIL import Image
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnSidewalkDecals_20261207'
S=P/'SourceAssets/Refinement/SidewalkDecals20261207'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
 baseline=read(E/'baseline.json');before=read(E/'scene_before.json');actual=read(P/'Scenes/LightGoesOn.json');pub=read(E/'publication.json');doc=actual
 assert sha(P/'Scenes/LightGoesOn.json')==pub['sceneSha256'],'Audit only the clean published scene'
 external={}
 if pub.get('parallelPublication'):
  curb=E.parent/'LightGoesOnStreetCurb_20261207';integration=read(curb/'integration.json')
  if not pub.get('parallelNonOwnEntitiesSha256'):
   assert sha(curb/'scene_before_publish.json')==pub['ownPublishedSceneSha256'];assert integration['sceneSha256']==pub['sceneSha256']
  own=read(E/'own_delta_entities.json');patches=own['orderedOwnEntities'];patchBy={e['id']:e for e in patches};doc=copy.deepcopy(before)
  doc['entities']=[patchBy.get(e['id'],e) for e in doc['entities']]+[e for e in patches if e['id'] not in {q['id'] for q in before['entities']}]
  assert hashlib.sha256((json.dumps(doc,ensure_ascii=False,indent=2)+'\n').replace('\n','\r\n').encode('utf-8')).hexdigest()==pub['ownPublishedSceneSha256']
  actualBy={e['id']:e for e in actual['entities']};assert all(actualBy[e['id']]==e for e in patches)
  if pub.get('parallelNonOwnEntitiesSha256'):
   nonOwn=[e for e in actual['entities'] if e['id'] not in patchBy]
   assert hashlib.sha256(json.dumps(nonOwn,ensure_ascii=False,separators=(',',':')).encode('utf-8')).hexdigest()==pub['parallelNonOwnEntitiesSha256']
  external={'evidence':'../LightGoesOnStreetCurb_20261207/integration.json','combinedEntities':len(actual['entities']),'addedCurbChunks':integration['addedCurbChunks'],'changedExistingEntities':integration['changedExisting']}
 old={e['id']:e for e in before['entities']};new={e['id']:e for e in doc['entities']}
 changed=[i for i in old if old[i]!=new[i]];added=list(new.keys()-old.keys());removed=list(old.keys()-new.keys())
 expected=['298ff92e-e319-50bc-b0b3-fcc9cb2623f8','47423e9c-c06b-502b-a09a-09a4a8788ac0']
 expectedAdded=14 if (E/'scattered_footprints.json').exists() else (10 if (E/'expansion.json').exists() else 4)
 assert sorted(changed)==sorted(expected) and not removed and len(added)==expectedAdded
 assert {k:v for k,v in doc.items() if k!='entities'}=={k:v for k,v in before.items() if k!='entities'}
 for i in changed:
  assert {k:v for k,v in old[i].items() if k!='components'}=={k:v for k,v in new[i].items() if k!='components'}
  assert [c for c in old[i]['components'] if c['type']!='Transform']==[c for c in new[i]['components'] if c['type']!='Transform']
 for i in added:
  assert sorted(c['type'] for c in new[i]['components'])==['ModelRenderer','Transform']
  assert next(c['data'] for c in new[i]['components'] if c['type']=='ModelRenderer')['renderType']=='decal'
 current={p.relative_to(P).as_posix():sha(p) for root in ['Assets','Scripts','Scenes','ProjectSettings'] for p in (P/root).rglob('*') if p.is_file()}
 current['ForestProject.json']=sha(P/'ForestProject.json');files=baseline['files']
 critical=['ForestProject.json','Scripts/leon_survival_controller.lua','Scripts/street_opening.lua','Scripts/WarehouseSequence_Runtime.lua','Assets/HandCombat/Enemy/PalmWhip.vclip','Assets/HandCombat/Enemy/PalmCatch.vclip','ProjectSettings/RenderSettings.json','ProjectSettings/PhysicsLayers.json']
 assert all(current[k]==files[k] for k in critical),'A protected control, opening, animation or global configuration changed'
 fileChanges=[k for k in files if current.get(k)!=files[k]];newFiles=sorted(current.keys()-files.keys())
 allowed=['Scenes/LightGoesOn.json']+['Assets/Slice/StreetAccumulation20261207/UniquePavingStains/'+q+'.mat' for q in ['01_capillary_crescent','02_dirty_runnel','05_drain_splash_skirt']]
 allowed+=['Assets/Slice/StreetAccumulation20261207/UniquePavingStains/'+q+'_Coverage.png' for q in ['01_capillary_crescent','02_dirty_runnel']]
 allowed+=['Assets/Slice/StreetAccumulation20261207/UniquePavingStains/'+q+s+'.png' for q in ['01_capillary_crescent','02_dirty_runnel'] for s in ['_Color','_WaterNormal','_WaterRoughness']]
 externalOld=[];pre=read(E/'expansion_baseline.json')['files'] if (E/'expansion_baseline.json').exists() else {}
 for k in fileChanges:
  if k in allowed:continue
  assert k in pre and current[k]==pre[k],'Unattributed existing-file change: '+k
  externalOld.append(k)
 assert sorted(k for k in fileChanges if k not in externalOld)==sorted(allowed),(fileChanges,newFiles)
 externalFiles=[k for k in newFiles if not k.startswith('Assets/Slice/SidewalkDecals20261207/')]
 if pre:
  assert all(k in pre and current[k]==pre[k] for k in externalFiles),'Parallel new files changed after frozen expansion baseline'
 else:assert all(k.startswith('Assets/Slice/StreetCurb20261207/') for k in externalFiles)
 ground=P/'SourceAssets/Refinement/StreetAccumulation20261207/Ground/build.py'
 spec=importlib.util.spec_from_file_location('sidewalk_readonly_triangles',ground);g=importlib.util.module_from_spec(spec);spec.loader.exec_module(g)
 index=g.index();samplers=[]
 actualBy={e['id']:e for e in actual['entities']}
 for e in actual['entities']:
  if e['name'] not in ['StreetRebuild/Ground/'+q for q in ['SlabA','SlabB','SlabC','SidewalkRepair','Joint']]:continue
  c=next(c['data'] for c in e['components'] if c['type']=='ModelRenderer');v,f=g.load_obj(index[c['model']['guid']]);m=g.matrix(e,actualBy);v=v@m[:3,:3].T+m[:3,3];samplers.append((e['name'],g.Sampler(v[f])))
 rows=[];textureIndex={}
 for p in (P/'Assets').rglob('*.png.meta'):
  j=read(p);textureIndex[j['guid']]=Path(str(p)[:-5])
 for record in pub['placements']:
  pos=record['position'];sx,sy,sz=record['halfExtents'];angle=math.radians(record['yaw']);c,s=math.cos(angle),math.sin(angle)
  zBounds=[pos[2]-abs(s)*sx-abs(c)*sz,pos[2]+abs(s)*sx+abs(c)*sz]
  band=[9.8,12.65] if pos[2]>6 else [0,2.4]
  assert band[0]<=zBounds[0] and zBounds[1]<=band[1],zBounds
  mat=read(P/record['material']);mask=np.asarray(Image.open(textureIndex[mat['textures']['coverage']['guid']]).convert('RGB'))[...,2]/255
  hits=[];gaps=0
  for u in np.linspace(.02,.98,28):
   for v in np.linspace(.02,.98,23):
    if mask[round(v*(mask.shape[0]-1)),round(u*(mask.shape[1]-1))]<.08:continue
    lx,lz=(2*u-1)*sx,(2*v-1)*sz;x,z=pos[0]+c*lx+s*lz,pos[2]-s*lx+c*lz
    hs=[(name,q.at(x,z)) for name,q in samplers];hs=[h for h in hs if h[1] is not None]
    if not hs:gaps+=1;continue
    name,y=max(hs,key=lambda h:h[1]);assert pos[1]-sy<=y<=pos[1]+sy,(record['entityId'],x,z,y)
    hits.append((name,y))
  assert hits and gaps/(gaps+len(hits))<.16
  physical={}
  if record['kind']=='standing_water':
   rough=np.asarray(Image.open(textureIndex[mat['textures']['roughness']['guid']]).convert('RGB'))[...,0]/255
   core=mask>=.98;weight=mask[core]*mat['parameters']['opacity']*mat['parameters']['roughnessWeight'];resolved=.9*(1-weight)+rough[core]*mat['parameters']['roughness']*weight
   physical={'roughnessCoreMedianCPUComposition':float(np.median(resolved)),'roughnessCoreMaxCPUComposition':float(np.max(resolved)),'coreSamples':int(core.sum()),'notGpuReadback':True}
  rows.append({'entityId':record['entityId'],'kind':record['kind'],'wholeProjectionZBounds':zBounds,'samples':len(hits),'jointGapSamples':gaps,'receiverNames':sorted(set(h[0] for h in hits)),'receiverYRange':[min(h[1] for h in hits),max(h[1] for h in hits)],'parameters':mat['parameters'],'physicalComposition':physical})
 result={'date':'2026-12-07','status':'PASS_SCOPED_SOURCE_AUDIT','baselineSceneSha256':baseline['sceneSha256'],'finalSceneSha256':pub['sceneSha256'],'originalEntities':len(old),'originalEntitiesUnchanged':len(old)-len(changed),'changedExistingDecals':changed,'addedVisualOnlyDecals':added,'removedEntities':removed,'changedAuthorFiles':fileChanges,'newRuntimeFiles':newFiles,'protectedOriginalFilesByteExact':len(files)-len(fileChanges),'allSceneSettingsUnchanged':True,'allOriginalPhysicsUnchanged':True,'mainRoadAndBasePavingAssetsUnchanged':True,'controllerAndBothAttackClipsUnchanged':True,'allOtherScriptsAndProjectSettingsUnchanged':True,'temporaryDriverPresent':(P/'Scripts/_StreetDetailNative.lua').exists(),'actualTriangleReceivers':rows,'limitations':['Triangle sampling is geometric containment, not a GPU reflection readback.','Native captures show existing direct/environment response; SSR does not independently trace the composed decal roughness. No SSR or lighting pipeline was changed.']}
 result['ownDeltaSceneSha256']=pub.get('ownPublishedSceneSha256',pub['sceneSha256']);result['parallelPublicationPreservedAndExcludedFromOwnDelta']=external;result['externalNewRuntimeFiles']=externalFiles
 result['externalChangedExistingAuthorFiles']=externalOld
 result['criticalProtectedFiles']={k:current[k] for k in critical}
 result['changedAuthorFiles']=[k for k in fileChanges if k not in externalOld]
 result['mainRoadAndBasePavingAssetsUnchangedInOwnDelta']=result.pop('mainRoadAndBasePavingAssetsUnchanged')
 result['allOriginalPhysicsUnchangedInOwnDelta']=result.pop('allOriginalPhysicsUnchanged');result['newRuntimeFiles']=[k for k in newFiles if k not in externalFiles]
 assert not result['temporaryDriverPresent'];save(E/'scope_audit.json',result);print(json.dumps({k:v for k,v in result.items() if k in ['status','protectedOriginalFilesByteExact','changedAuthorFiles','originalEntitiesUnchanged']}))
if __name__=='__main__':main()
