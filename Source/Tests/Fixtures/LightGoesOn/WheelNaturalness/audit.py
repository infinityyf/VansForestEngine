"""Exact final file boundary, PBR correctness, and unchanged scene checks."""
from pathlib import Path
import json,hashlib
from PIL import Image
import numpy as np
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnWheelNaturalness_20261207'
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest();read=lambda p:json.loads(p.read_text('utf-8-sig'))
def main():
 b=read(E/'baseline.json');pub=read(E/'publication.json');now={p.relative_to(P).as_posix():sha(p)for root in ['Assets','Scripts','Scenes','ProjectSettings']for p in(P/root).rglob('*')if p.is_file()}|{'ForestProject.json':sha(P/'ForestProject.json')}
 assert sha(P/'Scenes/LightGoesOn.json')==b['sceneSha256']==pub['sceneSha256'];assert set(now)==set(b['files']);changed=[k for k,v in b['files'].items()if now[k]!=v];assert set(changed)==set(pub['changedFiles'])and len(changed)==41
 assert all(now[k]==v for k,v in pub['runtimeFiles'].items());maps=[]
 for r in pub['wheelTraces']:
  mp=P/r['material'];mat=read(mp);assert mat['shader']['guid']=='740e0715-dc98-5662-be39-08e7d51a8c65';assert mat['parameters']['roughness']==1
  for key,suffix in [('basecolor','Color'),('coverage','Coverage'),('normal','Normal'),('roughness','Roughness')]:
   p=mp.with_name(mp.stem+'_'+suffix+'.png');meta=read(Path(str(p)+'.meta'));assert mat['textures'][key]['guid']==meta['guid'];settings=meta['settings'];assert settings['colorSpace']==('srgb'if key=='basecolor'else'linear');assert settings['normalMap']==(key=='normal');assert settings['textureStreaming']=='Resident'
   ar=np.asarray(Image.open(p));assert ar.shape[2]==4 and np.all(ar[:,:,3]==255)
   if key=='normal':
    n=ar[:,:,:3]/127.5-1;assert np.percentile(np.abs(np.linalg.norm(n,axis=2)-1),99)<.015
   if key=='coverage':assert ar[:,:,:3].max()>50 and ar[:,:,:3].min()==0
  maps.append(r['name'])
 assert not list((P/'Scripts').glob('_StreetDetailNative*'))
 j={'date':'2026-12-07','status':'PASS_SCOPE_AND_PBR_NATIVE_ART_SEPARATE','sceneSha256':pub['sceneSha256'],'entities':pub['entities'],'sceneBytesAndAllEntitiesSettingsExact':True,'changedRuntimeFiles':changed,'newOrDeletedRuntimeFiles':0,'unchangedOtherOriginalAuthorFiles':len(now)-41,'allFootprintsPuddlesMainRoadPavingGlobalRenderingControllerOpeningWarehouseAnimationExact':True,'independentPbrGroups':maps,'textureAlpha255CoverageOnce':True,'normalEncodingAndImportValid':True,'receiverBoundsUnchangedFromPriorTriangleAudit':'../LightGoesOnFootprintWheelVisibility_20261207/scope_audit.json','temporaryDriverAbsent':True}
 (E/'scope_audit.json').write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8');print(json.dumps({'status':j['status'],'sceneUnchanged':True,'changedFiles':41,'unchangedOtherFiles':len(now)-41,'pbrGroups':len(maps)}))
if __name__=='__main__':main()
