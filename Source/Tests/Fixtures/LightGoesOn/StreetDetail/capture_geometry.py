"""单独读取正式Editor实际子网格RT参与；与GI profile捕获互斥。"""
from pathlib import Path
import argparse,json,hashlib,subprocess,os,time,re
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207';ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n','utf-8')
ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);a=ap.parse_args();assert re.fullmatch('[A-Za-z0-9_-]+',a.run)
r=subprocess.run(['powershell','-NoProfile','-Command','Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW);assert not r.stdout.strip(),r.stdout
assert json.loads((E/'coordination.json').read_text('utf-8-sig'))['nativeLease']['released']is True
O=E/a.run;O.mkdir();scene=P/'Scenes/LightGoesOn.json';cfg=P/'ForestProject.json';before=sha(scene);cfgBefore=sha(cfg)
plan=O/'geometry_plan.json';save(plan,{'mode':'play','giMode':'clipmapDDGI','endAfterAcceptedFrames':128,'events':[],'captures':[],'captureGeometryParticipation':True})
env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS='30',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='1',FORESTENGINE_AUTOCLOSE_SECONDS='0',FORESTENGINE_AUTOMATION_GI_EVENT_PLAN=str(plan),FORESTENGINE_AUTOMATION_GI_EVENT_OUTPUT=str(O/'data'))
save(E/'coordination.json',{'state':'GI_GEOMETRY_CAPTURE_RUNNING','nativeLease':{'released':False}})
report={'date':'2026-12-07','type':'official_editor_geometry_participation_only','sceneSha256':before,'editorSha256':sha(EXE),'noSceneInjection':True,'noOSInput':True,'startUnix':time.time()}
try:
 with (O/'stdout.log').open('wb')as out,(O/'stderr.log').open('wb')as err:
  proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=out,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW);report['pid']=proc.pid;print('GEOMETRY_EDITOR_PID',proc.pid,flush=True)
  try:report['exitCode']=proc.wait(timeout=230)
  except subprocess.TimeoutExpired:proc.terminate();report['exitCode']=proc.wait(timeout=20);report['forcedTermination']=True
 text=(O/'stdout.log').read_text('utf-8',errors='replace')+(O/'stderr.log').read_text('utf-8',errors='replace')
 report.update(errors=[x for x in text.splitlines()if re.search(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',x,re.I)],sceneUnchanged=sha(scene)==before,configUnchanged=sha(cfg)==cfgBefore,editorClosed=True,endUnix=time.time())
 event=json.loads((O/'data/gi_event_report.json').read_text('utf-8-sig'));report['eventObservationComplete']=event['executionPassed'];report['geometryCaptured']=(O/'data/geometry_participation.json').is_file()
 save(O/'run.json',report);print(json.dumps(report,ensure_ascii=False),flush=True)
finally:save(E/'coordination.json',{'state':'NATIVE_STREET_DETAIL_REVIEW','nativeLease':{'released':True},'run':a.run})
assert report['exitCode']==0 and not report.get('forcedTermination')and not report['errors']and report['eventObservationComplete']and report['geometryCaptured']and report['sceneUnchanged']and report['configUnchanged'],report
