"""核对原生记录并清理本专项可重建或重复数据，保留最小可审阅证据。"""
from pathlib import Path
import json,hashlib,zipfile,subprocess,sys
from PIL import Image
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/Refinement/SidewalkVehiclePassages20261207';F=Path(__file__).parent;E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnWheelErosion_20261208';FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest();read=lambda p:json.loads(p.read_text('utf-8-sig'))
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
assert not(E/'completion.json').exists(),'单次清理，不重放历史发布或覆盖完成记录'
pub=read(E/'publication.json');audit=read(E/'scope_audit.json');r=read(E/'Native02/run.json');assert sha(P/'Scenes/LightGoesOn.json')==pub['sceneSha256']==audit['sceneSha256']
assert r['routeFinished']and r['exitCode']==0 and not r['errors']and r['recorderExit']==0 and r['editorClosed']and r['sceneRestored']and r['projectConfigUnchanged']and r['ownRuntimeResourcesUnchangedDuringRun']and not r['explicitActorPlacement']and not r.get('forcedTermination',False)
assert sha(E/'Native02/route_executed.lua.txt')==r['routeFileSha256'];assert sha(E/'Native02/launcher_executed.py.txt')==r['launcherSha256'];assert all(sha(P/k)==v for k,v in pub['runtimeFiles'].items())
assert not list((P/'Scripts').glob('_StreetDetailNative*'))and not list(E.rglob('capture.gate'))
busy=subprocess.run(['powershell','-NoProfile','-Command',f"Get-Process -Id {r['pid']} -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress"],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW);assert not busy.stdout.strip(),busy.stdout
movie=E/'eroded_wheel_marks_native.mp4';raw=E/'Native02/native_window.mp4';assert movie.stat().st_size>1000000
decode=subprocess.run([str(FF),'-hide_banner','-loglevel','error','-i',str(movie),'-f','null','NUL'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW);assert decode.returncode==0,decode.stderr
rawSha=sha(raw);deleted=[]
def remove(p,root,reason):
 p=p.resolve();root=root.resolve();assert p.is_file()and p.is_relative_to(root)and p!=root
 deleted.append({'path':p.relative_to(W).as_posix(),'bytes':p.stat().st_size,'sha256':sha(p),'reason':reason});p.unlink()
B=E/'Before';archive=E/'source_before.zip';old={p.name:{'sha256':sha(p),'bytes':p.stat().st_size}for p in B.iterdir()if p.is_file()}
with zipfile.ZipFile(archive,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=9)as z:
 for n in old:z.write(B/n,n)
with zipfile.ZipFile(archive)as z:
 assert z.testzip()is None
 for n,v in old.items():assert hashlib.sha256(z.read(n)).hexdigest()==v['sha256']
save(E/'source_before_archive.json',{'archive':archive.name,'sha256':sha(archive),'files':old,'restoredBytesVerified':True})
for n in old:remove(B/n,B,'改前制作源已逐字节校验压缩归档，删除重复展开文件')
assert B.resolve()==(E/'Before').resolve();B.rmdir()
R=E/'Native02';frames=read(R/'Review/frames.json');kept=[];pruned=[];names={'near_oblique_entry_and_worn_edges','eroded_curve_existing_light','weakening_terminal_original_flashlight'}
for a in frames['frames']:
 source=R/a['source'];crop=R/a['viewport'];assert sha(source)==a['sourceSha256']and sha(crop)==a['viewportSha256']and a['captureEvent'];assert Image.open(source).size==(2560,1440)and Image.open(crop).size==(1562,876)
 if a['source'].removesuffix('_lossless_window.png')in names:kept.append(a)
 else:pruned.append(dict(a,reason='重复角度已由连续成片保留'));remove(source,R,'重复无损窗口角度');remove(crop,R,'重复视口角度')
assert len(kept)==3;frames.update(frames=kept,reviewedCaptureCount=len(kept)+len(pruned),retainedCaptureCount=len(kept),prunedCaptures=pruned);save(R/'Review/frames.json',frames)
save(E/'media_provenance.json',{'date':'2026-12-08','nativeRun':'Native02/run.json','runSha256':sha(R/'run.json'),'nativeFrames':kept,'movie':{'path':movie.name,'sha256':sha(movie),'source':'Native02/native_window.mp4','sourceSha256':rawSha,'sourceRetiredAsDuplicateAfterFullOutputDecode':True,'processing':'crop=1562:876:406:156; libx264 threads4 preset fast crf20 yuv420p; no cuts or speed/color/exposure/lighting changes','fullDecodePassed':True},'actualOriginalInputOnly':True,'actorOrCameraPlacement':False,'firstRunFailurePreserved':'native_fixture_failure.json'})
for n in ['Native01','Native02']:
 p=E/n/'native_window.mp4'
 if p.exists():remove(p,E/n,'已有完整连续视口成片；重复窗口流删除，日志/来源SHA保留')
for dirname,run,final in [('LightGoesOnVehiclePassages_20261207','Native04','vehicle_passages_and_footprints_native.mp4'),('LightGoesOnContinuousWheelCurves_20261208','Native02','continuous_wheel_curves_native.mp4')]:
 D=E.parent/dirname;p=D/run/'native_window.mp4';assert(D/final).is_file()
 if p.exists():
  retired={'date':'2026-12-08','retiredRaw':p.relative_to(D).as_posix(),'retiredSha256':sha(p),'preservedContinuousMovie':final,'preservedMovieSha256':sha(D/final),'cleanupEvidence':'../LightGoesOnWheelErosion_20261208/cleanup.json','reason':'用户要求及时清理冗余；同一轮完整连续成片、关键无损图、日志及指纹保留'};save(D/'raw_window_retired_20261208.json',retired);remove(p,D,'历史阶段重复原始窗口流，保留该轮完整连续成片及关键失败/实景依据')
packet=read(S/'packet.json')
for n,v in packet['files'].items():
 p=S/'Packet'/n;assert sha(p)==v==sha(P/packet['runtimeRoot']/n);remove(p,S/'Packet','可重建发布暂存；当前运行文件与制作源完整保留')
freed=sum(a['bytes']for a in deleted)-archive.stat().st_size;cleanup={'date':'2026-12-08','status':'COMPLETE_VERIFIED_REDUNDANT_DATA_REMOVAL','deleted':deleted,'deletedBytes':sum(a['bytes']for a in deleted),'newVerifiedArchiveBytes':archive.stat().st_size,'freedByCleanupBytes':freed,'retainedCurrentContinuousVideos':1,'retainedCurrentLosslessViews':3,'beforeArchive':'source_before_archive.json','allResolvedTargetsWithinExplicitOwnEvidenceOrStaging':True,'sourceRuntimeAndFailureLogsPreserved':True};save(E/'cleanup.json',cleanup)
head=subprocess.run(['git','-c','safe.directory=D:/WorkSpace/ForestEngine/ForestEngine/ForestEngine','-C',str(W/'ForestEngine/ForestEngine'),'rev-parse','HEAD'],capture_output=True,text=True,check=True).stdout.strip();freeze={'date':'2026-12-08','sourceHEAD':head,'sceneSha256':sha(P/'Scenes/LightGoesOn.json'),'editorSha256':r['editorSha256'],'controllerSha256':sha(P/'Scripts/leon_survival_controller.lua'),'runtimeFiles':pub['runtimeFiles'],'sourceFiles':{p.relative_to(P).as_posix():sha(p)for p in S.rglob('*')if p.is_file()and '__pycache__'not in p.parts},'fixtureFiles':{p.relative_to(F).as_posix():sha(p)for p in F.rglob('*')if p.is_file()and '__pycache__'not in p.parts}};save(E/'freeze.json',freeze)
save(E/'completion.json',{'date':'2026-12-08','status':'OBLIQUE_ERODED_FADING_WHEEL_MARKS_IMPLEMENTED_NATIVE_SAMPLED_CLEANED','userArtAcceptanceSeparate':True,'baselineSceneSha256':pub['baselineSceneSha256'],'sceneSha256':freeze['sceneSha256'],'entities':pub['entities'],'changedWheelTextures':len(pub['changedRuntimeFiles']),'changedWheelReceivers':[a['name']for a in pub['changedEntities']],'retainedCorrectedFootprints':12,'allFootprintAssetsAndTransformsExact':True,'otherEntitiesExact':audit['otherEntitiesExact'],'unchangedAuthorFiles':audit['unchangedOriginalAuthorFiles'],'nativeRun':'Native02/run.json','nativeErrors':r['errors'],'routeFinished':r['routeFinished'],'sceneAndResourcesRestored':True,'firstRunStaleFacilityFailure':'native_fixture_failure.json','noActualVehicleDrivingClaim':True,'observationLimits':['围栏背光段和渐弱末端较暗；角色/纸叶遮挡局部','原照明/原有手电样本不代表所有角度的艺术接受'],'movie':movie.name,'media':'media_provenance.json','audit':'scope_audit.json','cleanup':'cleanup.json','freedByCleanupBytes':freed,'temporaryOwnDriverAndGateAbsent':True,'ownEditorClosedAndLeasesReleased':True})
claim={'date':'2026-12-08','owner':'01a25077-f704-7a52-9129-b6e8c52fcbc0','state':'ERODED_OBLIQUE_FADING_WHEEL_MARKS_NATIVE_REVIEWED_CLEANED_RELEASED','nativeLease':{'released':True},'gpuLease':{'released':True},'ownEditorClosed':True,'currentEvidence':str(E),'sceneSha256':freeze['sceneSha256'],'completion':'completion.json','doNotRestoreHistoricalSceneOrOverwriteOtherChats':True}
for n in ['LightGoesOnWheelErosion_20261208','LightGoesOnContinuousWheelCurves_20261208','LightGoesOnVehiclePassages_20261207','LightGoesOnWheelNaturalness_20261207','LightGoesOnFootprintWheelVisibility_20261207','LightGoesOnSidewalkDecals_20261207']:save(E.parent/n/'coordination.json',claim)
print(json.dumps({'freedByCleanupBytes':freed,'freedMiB':round(freed/1024**2,2),'deletedFiles':len(deleted),'retainedCurrentViews':3,'retainedCurrentContinuousVideo':movie.name,'sceneSha256':freeze['sceneSha256'],'leasesReleased':True}))
