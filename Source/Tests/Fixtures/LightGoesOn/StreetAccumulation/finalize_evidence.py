"""Freeze actual street delivery after native checks; never edits production assets or scene."""
from pathlib import Path
import hashlib,json,subprocess,ctypes
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207';S=P/'SourceAssets/Refinement/StreetAccumulation20261207'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
 subprocess.run(['python',str(F/'audit_scope.py')],check=True)
 audit=read(E/'scope_audit.json');sceneSha=sha(P/'Scenes/LightGoesOn.json');assert sceneSha==audit['sceneSha256']
 runs={k:read(E/k/'run.json')for k in ('Density04','Borrow05','WorkyardInspection02','CleanFinal')}
 wetPath=E/'WetSurfaceRevision/source_audit.json';wet=read(wetPath)if wetPath.exists()else None
 if wet:runs['WetSurface02']=read(E/'WetSurface02/run.json')
 for k,r in runs.items():
  assert r['editorClosed']and r['exitCode']==0 and not r['errors'],k
  if k=='CleanFinal':assert r['sceneUnchanged']and r['configUnchanged']and r['bootBlack']==2 and r['menu']==2 and not r['temporaryDriverLoaded']
  else:assert r['sceneRestored']and r['projectConfigUnchanged']and r['ownRuntimeResourcesUnchangedDuringRun']and r['routeFinished'],k
 previousVisual=wet['beforeSceneSha256']if wet else sceneSha
 assert runs['WorkyardInspection02']['formalSceneSha256']==previousVisual and runs['CleanFinal']['sceneSha256']==previousVisual
 if wet:
  assert wet['sceneSha256']==sceneSha==runs['WetSurface02']['formalSceneSha256']
  assert audit['physicsInputSha256']==read(E/'WetSurfaceRevision/before_scope_audit.json')['physicsInputSha256']
  assert wet['basePavingMaterialAndGeometryUnchanged']and not wet['engineOrGlobalRenderingChanges']
 revision=read(E/'UniquePavingStains/final_receiver_translation.json')
 assert revision['beforeSceneSha256']==runs['Density04']['formalSceneSha256']==runs['Borrow05']['formalSceneSha256']
 assert revision['sceneSha256']==previousVisual
 inspection=(E/'WorkyardInspection02/stdout.log').read_text('utf-8',errors='replace')
 assert inspection.count('ORIGINAL_FLASHLIGHT_VISIBLE')==7 and 'FLASHLIGHT_STATE_CONFIRMED' in inspection
 boundary=(E/'Borrow05/stdout.log').read_text('utf-8',errors='replace')
 assert boundary.count(' BOUNDARY_PASS ')==6 and boundary.count(' INTERNAL_TRAVERSAL_PASS ')==2
 files=[]
 for rel in audit['coreFilesExact']:files.append({'path':str((P/rel).relative_to(W)).replace('\\','/'),'sha256':sha(P/rel)})
 clips=[]
 for name in ('PalmWhip','PalmCatch'):
  p=P/f'Assets/HandCombat/Enemy/{name}.vclip';clips.append({'path':p.relative_to(P).as_posix(),'sha256':sha(p),'owner':'01a23edc-c247-7d30-b51e-a369b9231b11','changedByThisSceneTask':False})
 sourceFiles=[{'path':p.relative_to(P).as_posix(),'sha256':sha(p),'bytes':p.stat().st_size}for p in sorted(S.rglob('*'))if p.is_file()and '__pycache__'not in p.parts]
 fixtureFiles=[{'path':p.relative_to(W).as_posix(),'sha256':sha(p),'bytes':p.stat().st_size}for p in sorted(F.rglob('*'))if p.is_file()and '__pycache__'not in p.parts]
 binding={k:{'path':k+'/run.json','sha256':sha(E/k/'run.json'),'sceneSha256':r.get('formalSceneSha256',r.get('sceneSha256'))}for k,r in runs.items()}
 retainedEvidence=[{'path':p.relative_to(E).as_posix(),'bytes':p.stat().st_size,'sha256':sha(p)}for p in sorted(E.rglob('*'))if p.is_file()and p.name not in ('freeze.json','completion.json','coordination.json','disk_usage.json','retained_evidence_manifest.json')]
 save(E/'retained_evidence_manifest.json',retainedEvidence)
 engine=[{'path':r['path'],'sha256':sha(W/r['path']),'bytes':(W/r['path']).stat().st_size}for r in read(W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207/freeze.json')['engineSourceAndBinaries']]
 freeze={'date':'2026-12-07','type':'street_accumulation_production_freeze','status':'FROZEN_FOR_USER_REVIEW','sceneSha256':sceneSha,'entities':audit['entities'],'sourceHead':'034b1263c6431720c805010d3189e41b47356303','engineSourceAndBinaries':engine,'scopeAuditSha256':sha(E/'scope_audit.json'),'productionSceneDeltaSha256':sha(S/'scene_delta.json'),'runtimeManifestSha256':sha(E/'runtime_manifest.json'),'runtimeFiles':read(E/'runtime_manifest.json'),'protectedCoreFiles':files,'preservedConcurrentAnimation':clips,'authoringSources':sourceFiles,'fixtures':fixtureFiles,'nativeBindings':binding,'evidenceManifestSha256':sha(E/'retained_evidence_manifest.json')}
 save(E/'freeze.json',freeze)
 completion={'date':'2026-12-07','type':'scene_production_and_scoped_native_delivery','status':'COMPLETE_SCOPED_NATIVE_VERIFICATION_FROZEN_FOR_USER_REVIEW','project':str(P),'sceneSha256':sceneSha,'entities':1712,'addedEntities':349,'original1363EntitiesExact':True,'newRuntimeFiles':854,'newRuntimeLogicalBytes':56707352,'generatedIndependentPavingStains':5,'eachGeneratedStainUseCount':1,'sourcePrompts':'UniquePavingStains/generation_and_placement.json','scopeAuditSha256':sha(E/'scope_audit.json'),'freezeSha256':sha(E/'freeze.json'),'nativeBindings':binding,'nativeSupportRays':65,'nativeFacilityRays':12,'newBorrowCases':8,'originalFlashlightActuallyVisibleCaptures':7,'ordinaryFullStreetTour':'Density04/native_window.mp4','finalOrdinaryInspection':'WorkyardInspection02/native_window.mp4','finalChangeAfterFullTour':'Only one own stain X shifted+0.26m, all production Physics and all other components exact; see final_receiver_translation.json','warehouseGameplayExercised':False,'warehouseInteriorOrControllerChanged':False,'globalLightingGIExposureBloomChanged':False,'noComputerUseOrOSInput':True,'newProjectCopyOrWorktree':False,'runtimeHasNoHomeDirectoryDependency':True,'limits':['Scoped same-project Editor validation, no newly cooked Windows package or full performance acceptance.','Normal-night workyard remains dark; material/contact detail was additionally observed with the original player flashlight, not by changing global lighting.','Individual frames do not prove every viewing angle or zero temporal variation throughout the whole scene.'],'cleanup':'cleanup.json','diskUsage':'disk_usage.json','documentationPolicy':'documentation_policy.txt'}
 completion.update(newRuntimeFiles=audit['runtimeFiles'],newRuntimeLogicalBytes=audit['runtimeBytes'])
 if wet:completion.update(generatedSourceImagesTotal=7,eachActivePatternUseCount=1,followupCleanup='WetSurfaceRevision/cleanup.json')
 if wet:completion.update(finalOrdinaryInspection='WetSurface02/native_window.mp4',independentPBRWaterBodies=2,mainRoadMaterialsTexturesAndWaterPatternUnchanged=True,engineOrGlobalRenderingChanged=False,wetSurfaceSourceAudit='WetSurfaceRevision/source_audit.json',wetSurfaceVisualReview='WetSurfaceRevision/native_review.json',finalChangeAfterFullTour='Earlier one-stain translation, followed by two sidewalk projector poses and local PBR decal maps/materials only; all Physics, base paving, main road and global rendering remain exact. See WetSurfaceRevision/source_audit.json.')
 save(E/'completion.json',completion)
 save(E/'coordination.json',{'date':'2026-12-07','owner':'01a24e56-5a81-7ac2-84c2-0db143d8bc38','state':'FROZEN_READY_FOR_COORDINATOR_REVIEW','nativeLease':{'released':True},'gpuLease':{'released':True},'editorClosed':True,'sceneSha256':sceneSha,'entities':1712,'freezeSha256':sha(E/'freeze.json'),'completionSha256':sha(E/'completion.json'),'productionBoundary':['Scenes/LightGoesOn.json:349 own additions over exact1363 originals','Assets/Slice/StreetAccumulation20261207','Assets/Backdrop/StreetAccumulation20261207'],'doNotRestoreOldScene':True})
 print(json.dumps({k:v for k,v in completion.items()if k in ('status','sceneSha256','entities','addedEntities','newRuntimeLogicalBytes')},ensure_ascii=False))
if __name__=='__main__':main()
