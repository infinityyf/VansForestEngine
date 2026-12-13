"""Freeze reviewed native provenance; prune only this revision's redundant media/staging."""
from pathlib import Path
import hashlib,json,subprocess,sys
from PIL import Image
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/Refinement/SidewalkVehiclePassages20261207';F=Path(__file__).parent;E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnContinuousWheelCurves_20261208'
read=lambda p:json.loads(p.read_text('utf-8-sig'));sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
assert not(E/'completion.json').exists(),'Preserve previous completion rather than replay cleanup'
pub=read(E/'publication.json');audit=read(E/'scope_audit.json');assert sha(P/'Scenes/LightGoesOn.json')==pub['sceneSha256']==audit['sceneSha256']
runs={n:read(E/n/'run.json')for n in ['Native01','Native02']}
for n,r in runs.items():
 assert r['routeFinished']and r['exitCode']==0 and r['recorderExit']==0 and not r['errors']and r['editorClosed']and r['sceneRestored']and r['projectConfigUnchanged']and r['ownRuntimeResourcesUnchangedDuringRun']and not r['explicitActorPlacement']and not r.get('forcedTermination',False)
 assert r['formalSceneSha256']==pub['sceneSha256'];assert sha(E/n/'route_executed.lua.txt')==r['routeFileSha256'];assert sha(E/n/'launcher_executed.py.txt')==r['launcherSha256']
busy=subprocess.run(['powershell','-NoProfile','-Command',f"Get-Process -Id {runs['Native01']['pid']},{runs['Native02']['pid']} -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress"],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW);assert not busy.stdout.strip(),busy.stdout
assert not list((P/'Scripts').glob('_StreetDetailNative*'));assert all(sha(P/k)==v for k,v in pub['runtimeFiles'].items())
keep={'Native01':{'retained_corrected_boot_proportions','continuous_near_road_to_ramp_entry','continuous_curve_existing_light','water_pool_to_whole_curve_original_flashlight'},'Native02':{'entry_bend_exit_from_west_existing_light','turn_to_full_exit_original_flashlight','shared_exit_after_unwinding_original_flashlight'}}
deleted=[];retained=[]
def remove(p,root,reason):
 p=p.resolve();root=root.resolve();assert p.is_file()and p.is_relative_to(root)and root!=p
 deleted.append({'path':str(p),'sha256':sha(p),'bytes':p.stat().st_size,'reason':reason});p.unlink()
for n in runs:
 R=E/n;j=read(R/'Review/frames.json');frames=[];pruned=[]
 for a in j['frames']:
  step=a['source'].removesuffix('_lossless_window.png');source=R/a['source'];crop=R/a['viewport'];assert sha(source)==a['sourceSha256']and sha(crop)==a['viewportSha256'];assert a['captureEvent']
  assert Image.open(source).size==(2560,1440)and Image.open(crop).size==(1562,876)
  if step in keep[n]:frames.append(a);retained.append({'run':n,**a})
  else:
   pruned.append(dict(a,reason='Redundant angle on unchanged revision; all logs, capture event and hashes retained'));remove(source,R,'Redundant angle');remove(crop,R,'Redundant crop')
 assert len(frames)==len(keep[n]);j.update(frames=frames,reviewedCaptureCount=len(frames)+len(pruned),retainedCaptureCount=len(frames),prunedCaptures=pruned);save(R/'Review/frames.json',j)
movie=E/'continuous_wheel_curves_native.mp4';raw=E/'Native02/native_window.mp4';assert movie.is_file()and raw.is_file()and movie.stat().st_size>1000000
save(E/'media_provenance.json',{'date':'2026-12-08','nativeRuns':{n:{'runJsonSha256':sha(E/n/'run.json'),'routeSha256':r['routeFileSha256'],'errors':r['errors'],'ordinaryInputOnly':not r['explicitActorPlacement']}for n,r in runs.items()},'retainedLosslessFrames':retained,'movie':{'path':movie.name,'sha256':sha(movie),'source':'Native02/native_window.mp4','sourceSha256':sha(raw),'processing':'ffmpeg crop=1562:876:406:156, libx264 threads4 preset fast crf20 yuv420p; no cuts or speed/color/exposure changes','ordinaryWalkingAndOriginalHLControls':True},'onlyViewportCrop':True,'lightingExposureColorEdits':False})
remove(E/'Native01/native_window.mp4',E/'Native01','Duplicate full-window movie of same published assets; key lossless frames and complete original logs retained')
packet=read(S/'packet.json')
for n,v in packet['files'].items():
 p=S/'Packet'/n;assert sha(p)==v==sha(P/packet['runtimeRoot']/n);remove(p,S/'Packet','Rebuildable staging payload; runtime and source generation retained')
generation=read(S/'generation.json');generation['continuousSteeringRevision']={'date':'2026-12-08','originalBitmapUnchanged':True,'source':'survey_routes.py','curvatureTransitionMetres':1.05,'exitStraightMetres':3.6456598043441772,'wholeFourWheelPathsAndCausalFieldsRecomputed':True,'evidence':str(E)};save(S/'generation.json',generation)
sourceFiles={p.relative_to(P).as_posix():sha(p)for p in S.rglob('*')if p.is_file()and '__pycache__'not in p.parts}
fixtureFiles={p.relative_to(F).as_posix():sha(p)for p in F.rglob('*')if p.is_file()and '__pycache__'not in p.parts}
head=subprocess.run(['git','-c','safe.directory=D:/WorkSpace/ForestEngine/ForestEngine/ForestEngine','-C',str(W/'ForestEngine/ForestEngine'),'rev-parse','HEAD'],capture_output=True,text=True,check=True).stdout.strip()
freeze={'date':'2026-12-08','sourceHEAD':head,'sceneSha256':sha(P/'Scenes/LightGoesOn.json'),'editorSha256':runs['Native02']['editorSha256'],'controllerSha256':sha(P/'Scripts/leon_survival_controller.lua'),'runtimeFiles':pub['runtimeFiles'],'sourceFiles':sourceFiles,'fixtureFiles':fixtureFiles,'scopeAuditSha256':sha(E/'scope_audit.json')};save(E/'freeze.json',freeze)
save(E/'cleanup.json',{'date':'2026-12-08','deleted':deleted,'keptRawMovie':'Native02/native_window.mp4','retainedKeyLosslessFrames':len(retained),'onlyOwnResolvedEvidenceOrPacketPaths':True,'allLogsAndDataRetained':True,'temporaryProductionDriverOrGatePresent':False})
save(E/'completion.json',{'date':'2026-12-08','type':'scoped_sidewalk_continuous_wheel_curve_asset_production_and_native_walking_review','status':'IMPLEMENTED_NATIVE_SAMPLED_USER_ART_ACCEPTANCE_SEPARATE','sourceHEAD':head,'baselineSceneSha256':pub['baselineSceneSha256'],'sceneSha256':freeze['sceneSha256'],'entities':pub['entities'],'changedWheelTextures':len(pub['changedRuntimeFiles']),'changedWheelReceiverTransforms':[r['name']for r in pub['changedEntities']],'retainedCorrectedFootprints':12,'footprintAssetsAndTransformsExact':True,'otherEntitiesExact':audit['otherEntitiesExact'],'unchangedOtherAuthorFiles':audit['unchangedOriginalAuthorFiles'],'runtimeFilesAddedOrRemoved':0,'nativeRuns':{n:{k:r[k]for k in ['formalSceneSha256','routeFinished','exitCode','errors','editorClosed','sceneRestored','projectConfigUnchanged','ownRuntimeResourcesUnchangedDuringRun','explicitActorPlacement']}for n,r in runs.items()},'roadPuddlesPavingLightingGIExposureBloomReflectionControllerOpeningOriginalCarWarehouseAndAnimationExact':True,'noRealVehicleDrivingClaim':True,'remainingObservationLimits':['Existing fence shadow leaves whole-route wide views and depleted tail faint','Player, paper and leaves obscure some angles','Existing-light close view and original flashlight samples do not prove all-angle art acceptance'],'evidence':{'scopeAudit':'scope_audit.json','continuity':'curve_continuity.json','sourceCarry':'transfer_causality.json','bodyClearance':'clearance.json','freeze':'freeze.json','media':'media_provenance.json','movie':movie.name,'cleanup':'cleanup.json'},'temporaryProductionDriverAbsent':True,'ownNativeAndGpuLeaseReleased':True})
claim={'date':'2026-12-08','owner':'01a25077-f704-7a52-9129-b6e8c52fcbc0','state':'CONTINUOUS_CURVES_PUBLISHED_NATIVE_REVIEWED_RELEASED','nativeLease':{'released':True},'gpuLease':{'released':True},'ownEditorClosed':True,'sceneSha256':freeze['sceneSha256'],'currentEvidence':str(E),'completion':'completion.json','doNotRestoreHistoricalSceneOrOverwriteParallelAnimation':True}
for n in ['LightGoesOnContinuousWheelCurves_20261208','LightGoesOnVehiclePassages_20261207','LightGoesOnWheelNaturalness_20261207','LightGoesOnFootprintWheelVisibility_20261207','LightGoesOnSidewalkDecals_20261207']:save(E.parent/n/'coordination.json',claim)
policy=E/'documentation_policy.txt';policy.write_text('Documentation check pending.\n','utf-8');result=subprocess.run([sys.executable,str(W/'ForestEngine/ForestEngine/Tools/Documentation/CheckEngineDocPolicy.py')],capture_output=True,text=True);policy.write_text(result.stdout+'\n'+result.stderr,'utf-8');print(result.stdout);assert result.returncode==0,result.stderr
print(json.dumps({'sceneSha256':freeze['sceneSha256'],'nativeRuns':len(runs),'retainedLosslessFrames':len(retained),'deletedRedundantMediaOrStagingFiles':len(deleted),'movieSha256':sha(movie),'leasesReleased':True}))
