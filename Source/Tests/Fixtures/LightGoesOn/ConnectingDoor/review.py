"""Bounded same-project native framebuffer review; no desktop input or source scene writes."""
from pathlib import Path
import os,sys,json,subprocess,hashlib,math,time,argparse
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnConnectingDoorRedLight_20261210';exe=W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe';SP=P/'Scenes/LightGoesOn.json'
ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--office',action='store_true');a=ap.parse_args();out=E/a.run;out.mkdir(exist_ok=False)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
busy=subprocess.run(['powershell','-NoProfile','-Command','Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,renderdoccmd,qrenderdoc -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id'],capture_output=True,text=True).stdout.strip();assert not busy,('Existing native session',busy)
env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};pos=[12.9,1.8,-5.2]if a.office else[3.5,1.8,-5.2];target=[8.5,1.65,-5.5];d=[target[i]-pos[i]for i in range(3)];pitch=math.degrees(math.atan2(d[1],math.hypot(d[0],d[2])));yaw=math.degrees(math.atan2(d[2],d[0]))%360;pose=' '.join(str(x)for x in pos+[pitch,yaw,0]);env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOCLOSE_SECONDS='90',FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE=pose,FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(out),FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES='2',FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES='2',FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1');before=sha(SP);t=time.time()
with(out/'stdout.log').open('wb')as stdout,(out/'stderr.log').open('wb')as stderr:
 proc=subprocess.Popen([str(exe)],cwd=exe.parent,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW);(out/'launch.json').write_text(json.dumps(dict(pid=proc.pid,sceneBefore=before,exeSHA=sha(exe),pose=pose,purpose='Native visual readback, not a performance benchmark'),indent=2),'utf-8');print('NATIVE_STARTED',proc.pid,pose,flush=True)
 try:code=proc.wait(timeout=140)
 except subprocess.TimeoutExpired:proc.terminate();proc.wait(timeout=20);raise
r=dict(exitCode=code,elapsedSeconds=time.time()-t,sceneBefore=before,sceneAfter=sha(SP),sceneUnchanged=before==sha(SP));(out/'completion.json').write_text(json.dumps(r,indent=2),'utf-8');print('NATIVE_COMPLETE',json.dumps(r),flush=True);assert code==0 and r['sceneUnchanged']
