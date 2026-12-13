"""保留少量关键原生证据、失败样本和所有日志，冻结本轮实际完成范围。"""
from pathlib import Path
import json,hashlib,re,subprocess,time
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnSidewalkDecals_20261207';F=Path(__file__).parent
def read(p):return json.loads(p.read_text('utf-8-sig'))
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
pub=read(E/'publication.json');run=read(E/'Native11/run.json');clean=read(E/'Native12Clean/run.json')
assert run['routeFinished'] and not run['errors'] and run['sceneRestored'];assert clean['bootBlack']==2 and clean['menu']==2 and not clean['errors'] and clean['sceneUnchanged'] and not clean['temporaryDriverLoaded']
assert sha(P/'Scenes/LightGoesOn.json')==pub['sceneSha256']==run['formalSceneSha256']==clean['sceneSha256']
video=E/'sidewalk_final_native.mp4';assert video.stat().st_size>1000000
FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
decoded=subprocess.run([str(FF),'-v','error','-i',str(video),'-f','null','-'],capture_output=True,text=True,timeout=120,creationflags=subprocess.CREATE_NO_WINDOW);assert decoded.returncode==0,decoded.stderr
keep={'Native02':{'west_pool_return_oblique'},'Native03':{'gate_prints_close_ordinary'},'Native04':{'west_water_clear_slab'},'Native05':{'west_broken_water_same_review_angle'},'Native08':{'large_far_puddle_close'},'Native09':{'large_west_puddle_existing_lamp','large_far_puddle_close'},'Native11':{'workshop_large_current','east_small_current','loose_phone_step','loose_stop_step','residential_exit_prints','far_pool_current'}}
removed=[]
def remove(p):
 assert p.resolve().is_relative_to(E.resolve()) and p.is_file();removed.append({'path':p.relative_to(E).as_posix(),'bytes':p.stat().st_size,'sha256':sha(p)});p.unlink()
for d in E.iterdir():
 if not d.is_dir() or not re.fullmatch(r'Native\d+',d.name):continue
 selected=keep.get(d.name,set())
 for p in d.glob('*_lossless_window.png'):
  if p.name.removesuffix('_lossless_window.png') not in selected:remove(p)
 review=d/'Review'
 if review.exists():
  for p in review.glob('*_viewport.png'):
   if p.name.removesuffix('_viewport.png') not in selected:remove(p)
  index=review/'frames.json'
  if index.exists():
   j=read(index);j['frames']=[r for r in j['frames'] if (d/r['source']).exists()];j['retention']='Only clear key or representative failed samples retained; other viewpoints remain in the final native continuous recording where applicable.';save(index,j)
 if d.name!='Native11' and (d/'native_window.mp4').exists():remove(d/'native_window.mp4')
old=E/'sidewalk_native_continuous.mp4'
if old.exists():remove(old)
helper=F/'run_when_free.py'
if helper.exists():
 assert helper.resolve().is_relative_to(F.resolve());helper.unlink()
save(E/'cleanup.json',{'date':'2026-12-07','scope':str(E),'removedRedundantFiles':removed,'freedBytes':sum(r['bytes'] for r in removed),'retained':'Final continuous raw/native viewport video; six current lossless source frames and viewports; a few historical failure/inadequacy stills; all run logs/JSON and executed driver/layout snapshots. Project source assets and other chats untouched.','temporaryWaitingHelperRemoved':not helper.exists()})
history=read(E/'review_history.json');history['supersedingRun']='Native11';history['observations'] += [{'run':'Native07','status':'FAILED_WAYPOINT','detail':'Target approached the original building boundary; fixed only the verification waypoint, no actor or collision edits.'},{'run':'Native08','status':'FUNCTIONAL_PASS_VISUALLY_TOO_DARK','detail':'Large far pool and second footprint trail outside useful street-light cone; moved own decals, no light/exposure changes.'},{'run':'Native09','status':'PASS_BEFORE_LOOSE_PRINT_ADDITION','detail':'Large water and both trails reviewed; later four shared-texture loose prints added per user steering.'},{'run':'Native11','status':'FINAL_SCOPED_NATIVE_PASS','detail':'Twelve footprints, two large pools, two broken wet patches, actual existing-light response; no artistic acceptance inferred from log pass.'}];save(E/'review_history.json',history)
assert not(P/'Scripts/_StreetDetailNative.lua').exists();scene=read(P/'Scenes/LightGoesOn.json');assert not any(c['type']=='Script' and c['data'].get('path')=='Scripts/_StreetDetailNative.lua' for e in scene['entities'] for c in e['components'])
sources=P/'SourceAssets/Refinement/SidewalkDecals20261207';audit=read(E/'scope_audit.json');plan=read(E/'wheel_trace_plan.json')
result={'date':'2026-12-07','type':'sidewalk_decal_production_and_scoped_native_review','status':'CONFIGURED_AND_NATIVE_REVIEWED_WHEEL_TRACES_PLANNED_ONLY','sceneSha256':pub['sceneSha256'],'entities':len(scene['entities']),'ownAddedDecals':14,'ownChangedExistingDecals':2,'largeConnectedPools':2,'brokenWetPatches':2,'footprints':12,'newRuntimeFiles':len(pub['runtimeFiles']),'runtimeSha256':pub['runtimeFiles'],'sourceAssetsSha256':{p.relative_to(P).as_posix():sha(p) for p in sources.rglob('*') if p.is_file()},'nativeRun':'Native11/run.json','nativeRunSha256':sha(E/'Native11/run.json'),'cleanLifecycle':'Native12Clean/run.json','cleanLifecycleSha256':sha(E/'Native12Clean/run.json'),'scopeAuditSha256':sha(E/'scope_audit.json'),'mainRoadOrGlobalRenderingChangesByThisChat':False,'allNonOwnSceneEntitiesPreserved':True,'wheelPlan':{'status':plan['status'],'candidates':len(plan['candidates']),'newWheelEntities':0,'path':'wheel_trace_plan.json','sha256':sha(E/'wheel_trace_plan.json')},'media':{'source':'Native11/native_window.mp4','sourceSha256':sha(E/'Native11/native_window.mp4'),'viewport':'sidewalk_final_native.mp4','viewportSha256':sha(video),'cropXYWH':[406,156,1562,876],'colorExposureChanges':False,'decodeErrors':decoded.stderr},'temporaryProductionDriverRemoved':True,'nativeLeaseReleased':True,'gpuLeaseReleased':True,'editorClosed':clean['editorClosed'],'limitations':audit['limitations']+['Ordinary-distance footprints are subtle; fine tread cannot be resolved at every distance.','Large pools are a thin wet surface on existing paving; no new water depth geometry.','Wheel traces remain a measured plan and are not included in production or native acceptance.']}
save(E/'completion.json',result);save(E/'coordination.json',{'date':'2026-12-07','owner':'01a25077-f704-7a52-9129-b6e8c52fcbc0','state':'COMPLETED_SCOPED_NATIVE_REVIEW_WHEELS_PLANNED','nativeLease':{'released':True},'gpuLease':{'released':True},'editorClosed':True,'sceneSha256':pub['sceneSha256'],'entities':len(scene['entities']),'productionBoundary':['Own independent sidewalk decals and their assets only'],'doNotRestoreOldScene':True})
print(json.dumps({'status':result['status'],'entities':len(scene['entities']),'footprints':12,'largePools':2,'wheelCandidates':len(plan['candidates']),'freedBytes':sum(r['bytes'] for r in removed)}))
