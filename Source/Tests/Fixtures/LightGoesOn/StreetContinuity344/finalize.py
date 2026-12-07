"""Consolidate owned source/evidence and prepare a strictly bounded stage cleanup."""
import hashlib,json,shutil,sys
from pathlib import Path
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');F=W/'ForestEngine/ForestEngine';M=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetContinuity344_20261205'
P=W/'.scratch/StreetSurface344';R=W/'RuntimeSnapshots/RendererClipmapGI_20261204'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,x):p.write_text(json.dumps(x,ensure_ascii=False,indent=2)+'\n','utf8')
manifest=read(E/'manifest.json');current=sha(M/'Scenes/LightGoesOn.json')
assert current==manifest['sceneSHA256']=='f872064fe3d644fe19090466b8766f05dd720b2bec05ed7b3490cbcb398f1fe9'
static=read(E/'static-verification.json');life=read(E/'lifecycle_final/lifecycle.json')
assert static['sceneSHA256']==current and life['sceneSHA256']==current and life['passed']
route=read(E/'row_play01/route.json');restore=read(E/'row_play01/restore.json')
assert route['passed'] and restore['exact'] and restore['temporaryScriptRemoved']
assert restore['sceneSHA256']=='29a04d8b3596503bc88175d43201f9b9be28671d4b888e9c09cb2f17828c8085'
native={}
for name in ['screenshot_position01','window_ground01','curb_material01','debris_close01','final_ground01']:
 d=read(E/name/'native/profile-validation.json')
 assert d['passed'] and d['exit_code']==0 and d['normal_shutdown'] and d['allocations_zero'] and not d['errors']
 native[name]={'sceneSHA256':d['scene_sha256'],'passed':True,'normalShutdown':True,'vmaZero':True,'errors':[]}
row=M/'SourceAssets/Refinement/StreetContinuity344'
shutil.copyfile(M/'Tools/ArrangeStreetRow344.py',row/'ArrangeStreetRow344.py')
for name in ['row-plan.json','row-publication.json','row-new-entities.json']:shutil.copyfile(E/name,row/name)
shutil.copyfile(E/'Surface/geometry.json',M/'SourceAssets/Refinement/StreetSurface344/geometry.json')
for name in ['StreetSurface344','StreetPaint344']:
 dest=M/'SourceAssets/Refinement'/name
 assert all(sha(dest/'Source'/k)==v for k,v in read(dest/'source_manifest.json').items())
 assert all(sha(M/k)==v for k,v in read(dest/'runtime_manifest.json').items())
sourceFiles={}
for name in ['StreetSurface344','StreetPaint344','StreetContinuity344']:
 for p in sorted((M/'SourceAssets/Refinement'/name).rglob('*')):
  if p.is_file():sourceFiles[p.relative_to(M).as_posix()]=sha(p)
save(E/'published-source-manifest.json',sourceFiles)
records=[]
assert P.resolve()==Path('D:/WorkSpace/ForestEngine/.scratch/StreetSurface344')
for p in sorted(P.rglob('*')):
 assert not p.is_symlink() and not p.is_junction(),p
 if not p.is_file():continue
 rel=p.relative_to(P);parts=rel.parts
 packet='StreetPaint344' if parts[0]=='Paint' else 'StreetSurface344'
 rem=Path(*parts[1:]) if packet=='StreetPaint344' else rel
 if rem.parts[0]=='Runtime':dest=M/Path(*rem.parts[1:])
 elif rem.parts[0]=='Source':dest=M/'SourceAssets/Refinement'/packet/rem
 elif len(rem.parts)==1 and rem.suffix=='.json':dest=M/'SourceAssets/Refinement'/packet/rem
 else:
  dest=E/'Surface/Iterations'/rel
  if dest.suffix=='.py':dest=dest.with_suffix('.py.txt')
 h=sha(p)
 if not dest.exists():dest.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,dest)
 assert sha(dest)==h,(p,dest)
 records.append({'path':rel.as_posix(),'sha256':h,'bytes':p.stat().st_size,'preserved':str(dest)})
save(E/'stage-cleanup-plan.json',{'date':'2026-12-05','target':str(P.resolve()),'allFilesPreservedAndSHA256Verified':True,'files':records,'logicalBytes':sum(x['bytes'] for x in records),'scope':'Only this task owned resource packet. Runtime/Source merged into sole project; different iterations preserved in evidence. No other tasks, project, Library or Runtime snapshot deletion.'})
manifest['status']='PUBLISHED_NATIVE_CHECKS_PASSED_VISUAL_SCOPE_RECORDED';save(E/'manifest.json',manifest)
summary={'date':'2026-12-05','type':'Street continuity and wet ground verification','status':'PUBLISHED_CHECKED_STOPPED','baselineSceneSHA256':manifest['baselineSceneSHA256'],'sceneSHA256':current,'editorSHA256':sha(R/'Release/ForestEditor.exe'),'row':{'groups':read(E/'row-plan.json')['buildingGroups'],'foundationGapsMeters':read(E/'row-plan.json')['gapsMeters']},'surface':{'geometry':read(E/'Surface/geometry.json'),'leaves':1211,'twigs':177,'stones':490,'discardedObjects':21,'newDebrisTriangles':98080,'paintTriangles':8278,'paintOffsetMeters':.00085,'runtimeFiles':len(manifest['files']),'sourceFiles':len(sourceFiles)},'cpu':static,'actualInputPlay':{'passed':route['passed'],'errors':route['errors'],'normalShutdown':route['normalShutdown'],'vmaZero':route['vmaZero'],'restored':restore,'scope':'Four street positions using existing W/mouse controller/camera on pre-paint 29a. Final delta is only paint renderer/assets.'},'nativePreviews':native,'finalLifecycle':life,'limitations':['No complete Cook of historical Windows package.','No exhaustive arbitrary camera or exact pixel identity acceptance.','PBR wetness only; no liquid simulation.','Background interiors not enterable; enemy visual changes paused.','No performance/FPS acceptance.'],'sourceAndRuntimeIndependentOfScratch':True,'engineImplementationChanges':False,'retainedGICloudFogLightPostProcessConfig':True}
save(E/'final-verification.json',summary)
print(json.dumps({'sceneSHA256':current,'nativePassed':len(native),'finalTwoPlayPassed':True,'sourceFiles':len(sourceFiles),'stagedFilesPreserved':len(records),'stageLogicalBytes':sum(x['bytes'] for x in records)},ensure_ascii=False))
