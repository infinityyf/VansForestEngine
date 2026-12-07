"""Freeze protected inputs, scoped changes, artifacts and local documentation links."""
from pathlib import Path
import difflib,hashlib,json,re,sys
from urllib.parse import unquote
from datetime import datetime,timezone,timedelta
sys.dont_write_bytecode=True
from audit import W,F,P,E,OWNER,sha,save

original=(E/'Inputs/LightGoesOn.json').read_bytes();scene=P/'Scenes/LightGoesOn.json';current=scene.read_bytes();expected=original
for old,new in [(b'"shapeMode": 0',b'"shapeMode": 1'),(b'"shapeIntensity": 0.35',b'"shapeIntensity": 1.1'),(b'"streakLength": 24.0',b'"streakLength": 64.0'),(b'"streakAttenuation": 0.72',b'"streakAttenuation": 0.6')]:
 assert expected.count(old)==1;expected=expected.replace(old,new,1)
assert current==expected,'Unexpected scene change; never restore an older whole scene'
assert len(json.loads(current)['entities'])==1305
assert not (P/'Scripts/AnamorphicReview.lua').exists()
baseline=json.loads((E/'current_baseline.json').read_text('utf8'));protected={}
for path,value in baseline['files'].items():
 p=Path(path)
 if P/'Scripts' in p.parents or P/'ProjectSettings' in p.parents:
  actual=sha(p.read_bytes());assert actual==value['sha256'],path;protected[path]=actual
assert json.loads((P/'ForestProject.json').read_text('utf8'))['defaultScene']=='Scenes/LightGoesOn.json'
entry=(P/'Tools/OpenEditor.ps1').read_text('utf8');assert '.build/cmake-win/ForestEngine/Release/ForestEditor.exe' in entry
patch=[];sources={}
before=E/'Inputs/Before'
for old in before.rglob('*'):
 if not old.is_file():continue
 rel=old.relative_to(before);new=F/rel;a=old.read_bytes();b=new.read_bytes();sources[str(rel)]={'before':sha(a),'after':sha(b)}
 if old.suffix!='.spv' and a!=b:patch.extend(difflib.unified_diff(a.decode('utf-8-sig').splitlines(True),b.decode('utf-8-sig').splitlines(True),fromfile='before/'+str(rel),tofile='after/'+str(rel)))
for rel in ['EngineAssets/Shaders/PostProcess/BloomStreak/BloomStreak.comp','EngineAssets/Shaders/PostProcess/BloomStreak/BloomStreakcomp.spv']:
 p=F/rel;sources[rel]={'before':None,'after':sha(p.read_bytes())}
 if p.suffix!='.spv':patch.extend(difflib.unified_diff([],p.read_text('utf8').splitlines(True),fromfile='/dev/null',tofile=rel))
patch.extend(difflib.unified_diff(original.decode('utf8').splitlines(True),current.decode('utf8').splitlines(True),fromfile='before/LightGoesOn.json',tofile='after/LightGoesOn.json'))
materials={}
for old,rel in [('Mat_U01_G2_Diffuser_Emit.before.mat','Assets/Slice/Materials/Mat_U01_G2_Diffuser_Emit.mat'),('Mat_K19B2_Tube.before.mat','Assets/Slice/Materials/K19B2/Mat_K19B2_Tube.mat')]:
 a=(E/'Inputs'/old).read_bytes();b=(P/rel).read_bytes();materials[rel]={'before':sha(a),'after':sha(b)}
 patch.extend(difflib.unified_diff(a.decode('utf8').splitlines(True),b.decode('utf8').splitlines(True),fromfile='before/'+rel,tofile='after/'+rel))
(E/'scoped_changes.patch').write_text(''.join(patch),'utf8')
artifacts={};runtime=W/'ForestEngine/.build/cmake-win/ForestEngine'
for config in ['Release','Debug']:
 for p in (runtime/config).iterdir():
  if p.suffix.lower() in ('.exe','.dll'):artifacts[str(p)]={'sha256':sha(p.read_bytes()),'bytes':p.stat().st_size}
shaderProof={}
for name in ('BloomShape','BloomStreak'):
 blob=(F/('EngineAssets/Shaders/PostProcess/'+name+'/'+name+'comp.spv')).read_bytes();staged=(runtime/('EngineAssets/Shaders/PostProcess/'+name+'/'+name+'comp.spv')).read_bytes();captured=(E/'P1_HDR_Street07'/(name+'.spv')).read_bytes()
 assert blob==staged==captured;shaderProof[name]={'sourceStagedCapturedMatch':True,'sha256':sha(blob)}
finalRun=json.loads((E/'Final_Default35/run.json').read_text('utf8'));assert finalRun['scene']==finalRun['testScene']==sha(current) and not finalRun['errors'] and finalRun['normalShutdown']
assert finalRun['editor']==artifacts[str(runtime/'Release/ForestEditor.exe')]['sha256']
deleted=[]
for name in ('P0_detail.jpg','P1_Reference_Play16/window36.jpg'):
 p=(E/name).resolve();assert E.resolve() in p.parents
 if p.is_file():deleted.append({'path':str(p),'sha256':sha(p.read_bytes()),'reason':'Owned invalid overlapping crop or duplicate full-window derivative; original native movie/raw capture retained'});p.unlink()
save(E/'cleanup.json',dict(deleted=deleted,sharedFFmpeg='ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe',mediaToolCopiesCreated=0,projectCopiesCreated=0,runtimeCopiesCreated=0))
for p in Path(__file__).parent.glob('*.py'):compile(p.read_text('utf8'),str(p),'exec')
save(E/'final_fingerprints.json',dict(date='2026-12-06',type='Frozen scoped implementation and native artifact handoff',frozenAt=datetime.now(timezone(timedelta(hours=8))).isoformat(),owner=OWNER,sceneBefore=sha(original),sceneAfter=sha(current),entityCount=1305,sceneOnlyFourBloomValuesChanged=True,protectedScriptsAndSettings=protected,sourceChanges=sources,materials=materials,shaderProof=shaderProof,artifacts=artifacts,formalEntry=str(P/'Tools/OpenEditor.ps1'),finalNativeReopen='Final_Default35/run.json',limits='Bounded single-device native scopes; no Ghost/Halo/offscreen-source reconstruction, full-game FPS acceptance or historical package recook'))
save(E/'documentation_links.json',{'state':'CHECKING'})
pages=[W/'EngineDoc/02_Plans/Rendering/灯火如常_真实灯具横向光晕_实施方案_20261206.md',W/'EngineDoc/04_RefactorAndOptimization/Rendering/灯火如常_真实灯具横向光晕_原生实施验证_20261206.md',W/'EngineDoc/05_Research/Rendering/横向拉丝Bloom与LensFlare_业界做法及灯火如常接入调研_20261206.md']
missing=[];count=0
for page in pages:
 for match in re.finditer(r'!?\[[^\]\n]*\]\((<[^>\n]+>|[^\s)]+)\)',page.read_text('utf8')):
  url=match[1].strip('<>')
  if url.startswith(('#','https:','http:','mailto:')):continue
  target=(page.parent/unquote(url.split('#',1)[0])).resolve();count+=1
  if not target.exists():missing.append(dict(page=str(page),target=str(target)))
save(E/'documentation_links.json',dict(status='FAIL' if missing else 'PASS',pages=list(map(str,pages)),localLinksChecked=count,missing=missing))
assert not missing,missing
print(json.dumps(dict(scene=sha(current),entityCount=1305,protectedSourceFiles=len(protected),matchedShaderModules=len(shaderProof),localLinksChecked=count,cleanupCount=len(deleted)),ensure_ascii=False))
