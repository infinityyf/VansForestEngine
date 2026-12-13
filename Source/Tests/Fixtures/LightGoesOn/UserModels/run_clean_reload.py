"""Two native Play/Stop cycles of the installed formal scene, without a test component."""
from pathlib import Path
import json,hashlib,subprocess,os,time,re
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelIntegration_20261208';OUT=E/'Installed05_CleanReload'
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
 inventory=subprocess.run(['powershell','-NoProfile','-Command','Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
 assert not inventory.stdout.strip(),inventory.stdout
 for relative in ['Projects/LightGoesOnPhoneGround_20261208','Projects/LightGoesOnSidewalkDecals_20261207','Animation/LightGoesOnEnemyKimodoAttacks_20261207']:
  path=W/'EngineDoc/07_Evidence'/relative/'coordination.json';lease=read(path)
  if lease.get('currentEvidence'):lease=read(Path(lease['currentEvidence'])/'coordination.json')
  assert lease['nativeLease']['released'],path
 assert not(P/'Scripts/_EnemyKimodoNative.lua').exists()
 OUT.mkdir();scene=sha(P/'Scenes/LightGoesOn.json');config=sha(P/'ForestProject.json');lease=read(E/'coordination.json')
 lease.update(state='INSTALLED_CLEAN_RELOAD',productionPromoted=True,nativeLease=dict(released=False,run=OUT.name),gpuLease=dict(released=False),blenderLease=dict(released=True));save(E/'coordination.json',lease)
 result=dict(date='2026-12-08',type='installed formal scene no-driver two Play/Stop cycles',sceneSha256=scene,editorSha256=sha(EXE),cyclesRequested=2,noOSInput=True,noSceneMutation=True,startUnix=time.time())
 env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS='4',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='2',FORESTENGINE_AUTOCLOSE_SECONDS='0')
 try:
  with(OUT/'stdout.log').open('wb')as output,(OUT/'stderr.log').open('wb')as error:
   proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=output,stderr=error,creationflags=subprocess.CREATE_NO_WINDOW);result['editorPid']=proc.pid;print('CLEAN_EDITOR_PID',proc.pid,flush=True)
   try:result['exitCode']=proc.wait(timeout=180)
   except subprocess.TimeoutExpired:proc.terminate();result['exitCode']=proc.wait(timeout=20);result['forcedTermination']=True
  text=(OUT/'stdout.log').read_text('utf-8',errors='replace')+(OUT/'stderr.log').read_text('utf-8',errors='replace')
  result.update(errors=[x for x in text.splitlines()if re.search(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',x,re.I)],bootBlack=text.count('[StreetOpening] BootBlack'),menu=text.count('[StreetOpening] Menu'),sceneUnchanged=sha(P/'Scenes/LightGoesOn.json')==scene,configUnchanged=sha(P/'ForestProject.json')==config,temporaryDriverLoaded=any(x in text for x in ['[KimodoAttackNative]','_EnemyKimodoNative.lua']),editorClosed=True,endUnix=time.time());save(OUT/'run.json',result)
 finally:
  lease.update(state='INSTALLED_FINAL_AUDIT',nativeLease=dict(released=True),gpuLease=dict(released=True),ownEditorClosed=True);save(E/'coordination.json',lease)
 print(json.dumps(result),flush=True)
 assert result['exitCode']==0 and not result.get('forcedTermination')and not result['errors']and result['bootBlack']==2 and result['menu']==2 and result['sceneUnchanged']and not result['temporaryDriverLoaded'],result
if __name__=='__main__':main()
