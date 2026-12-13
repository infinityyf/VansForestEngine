"""Reopen the restored formal scene for two default menu Play/Stop cycles; no injected script."""
from pathlib import Path
import os,subprocess,json,hashlib,time,re,argparse
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe'
E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,j):p.write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8')
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',default='Native04Clean');a=ap.parse_args();assert re.fullmatch(r'[A-Za-z0-9_-]+',a.run)
 OUT=E/a.run
 inventory=subprocess.run(['powershell','-NoProfile','-Command','Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,renderdoccmd,qrenderdoc,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
 assert not inventory.stdout.strip(),inventory.stdout
 assert not(P/'Scripts/_StreetDetailNative.lua').exists()
 OUT.mkdir();scene=sha(P/'Scenes/LightGoesOn.json');cfg=sha(P/'ForestProject.json')
 env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
 env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS='8',FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES='2',FORESTENGINE_AUTOCLOSE_SECONDS='0')
 r={'date':'2026-12-07','kind':'formal_scene_without_test_components','sceneSha256':scene,'editorSha256':sha(EXE),'cyclesRequested':2,'noOSInput':True,'startUnix':time.time()}
 save(E/'coordination.json',{'state':'CLEAN_FORMAL_LIFECYCLE_RUNNING','nativeLease':{'released':False}})
 try:
  with(OUT/'stdout.log').open('wb')as out,(OUT/'stderr.log').open('wb')as err:
   proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=out,stderr=err,creationflags=subprocess.CREATE_NO_WINDOW);r['pid']=proc.pid;print('CLEAN_EDITOR_PID',proc.pid,flush=True)
   try:r['exitCode']=proc.wait(timeout=200)
   except subprocess.TimeoutExpired:proc.terminate();r['exitCode']=proc.wait(timeout=20);r['forcedTermination']=True
  text=(OUT/'stdout.log').read_text('utf-8',errors='replace')+(OUT/'stderr.log').read_text('utf-8',errors='replace')
  r.update(errors=[x for x in text.splitlines()if re.search(r'\[(?:ERROR|FATAL)\]|Validation Error|VUID-|Faulted Scripts/',x,re.I)],bootBlack=text.count('[StreetOpening] BootBlack'),menu=text.count('[StreetOpening] Menu'),sceneUnchanged=sha(P/'Scenes/LightGoesOn.json')==scene,configUnchanged=sha(P/'ForestProject.json')==cfg,temporaryDriverLoaded='[StreetDetailNative]'in text,editorClosed=True,endUnix=time.time())
  save(OUT/'run.json',r);print(json.dumps(r),flush=True)
 finally:save(E/'coordination.json',{'state':'READY_FOR_FINAL_AUDIT','nativeLease':{'released':True}})
 assert r['exitCode']==0 and not r.get('forcedTermination')and not r['errors']and r['bootBlack']==2 and r['menu']==2 and r['sceneUnchanged']and not r['temporaryDriverLoaded'],r
if __name__=='__main__':main()
