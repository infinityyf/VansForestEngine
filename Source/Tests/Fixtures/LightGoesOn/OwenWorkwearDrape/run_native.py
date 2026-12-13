"""Read-only native Preview captures for the chair garment. No authored scene writes."""
import sys, json, math, os, hashlib, subprocess
from pathlib import Path
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';B=W/'ForestEngine/.build/cmake-win/ForestEngine'
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'Shadow308'))
from guard308 import require_idle
label=sys.argv[1];E=W/'EngineDoc/07_Evidence/AssetsBuild/OwenWorkwearDrape_20261210';out=E/label
if out.exists():raise RuntimeError('Fresh output required')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
positions=[(3.0,1.48,.85),(2.05,1.20,-.50),(4.60,1.15,-1.80)]
targets=[(3.02,.72,-1.82),(3.02,.67,-1.82),(3.02,.65,-1.82)]
def angle(pos,target):
 d=[target[i]-pos[i] for i in range(3)];return [math.degrees(math.atan2(d[1],math.hypot(d[0],d[2]))),math.degrees(math.atan2(d[2],d[0])),0]
angles=[angle(p,t) for p,t in zip(positions,targets)];base=positions[0];rotation=angles[0]
keys=[]
for i,(pos,rot) in enumerate(zip(positions,angles)):
 for f in (i*72,i*72+71):keys.append({'frame':f,'offset':[pos[j]-base[j] for j in range(3)],'rotation':[rot[j]-rotation[j] for j in range(3)]})
config={'output':str(out),'width':1920,'height':1080,'projectRendering':True,'play':False,'scene':'Scenes/LightGoesOn.json',
 'fixedPreviewDeltaSeconds':1/60,'position':base,'rotation':rotation,'fieldOfViewDegrees':55,'warmupFrames':96,'keys':keys,'captureFrames':[160,232,304],'captureDisplayOnly':True,'serializeFrames':True}
configPath=E/(label+'_config.json');configPath.write_text(json.dumps(config,indent=2)+'\n','utf8')
before=sha(P/'Scenes/LightGoesOn.json');exe=B/'Release/ForestContractTests.exe'
garment=P/'Assets/Props/Workshop/GreenHoodieDraped_20261210/GreenHoodie_Draped.glb';garment_before=sha(garment) if garment.exists() else None
env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
require_idle()
with (E/(label+'_stdout.log')).open('wb') as log:
 result=subprocess.run([str(exe),'--gi-receiver-motion-editor',str(P),str(configPath)],cwd=B,env=env,stdout=log,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
report={'label':label,'returncode':result.returncode,'sceneBefore':before,'sceneAfter':sha(P/'Scenes/LightGoesOn.json'),'garmentBefore':garment_before,'garmentAfter':sha(garment) if garment.exists() else None,'executableSHA256':sha(exe),'views':['outside_window','indoor_near','side'],'scope':'Native EditorAPI Preview fixed observer. No player interaction or continuous walkthrough acceptance.'}
report['sceneUnchanged']=report['sceneBefore']==report['sceneAfter'];(E/(label+'_receipt.json')).write_text(json.dumps(report,indent=2)+'\n','utf8')
print(json.dumps(report));sys.exit(result.returncode or int(not report['sceneUnchanged']))
