"""Static material inspection with temporary neutral lights; no locomotion or production lighting change."""
from pathlib import Path
import json,os,sys,subprocess,argparse,uuid,re,hashlib
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=W/'ForestEngine/ForestEngine';E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnWarehouseDetail_20261211'
ap=argparse.ArgumentParser();ap.add_argument('--name',required=True);ap.add_argument('--pose',required=True);ap.add_argument('--output-root');ap.add_argument('--north',action='store_true');a=ap.parse_args();assert re.fullmatch(r'[A-Za-z0-9_]+',a.name)
if a.output_root:
 E=Path(a.output_root).resolve();E.relative_to((W/'EngineDoc/07_Evidence').resolve());E.mkdir(parents=True,exist_ok=True)
scene=P/'Scenes/LightGoesOn.json';original=scene.read_bytes();text=original.decode('utf-8');m=re.search(r'\n( *)\]\s*\}\s*$',text);lights=[]
def uid(k):return str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/WarehouseStaticInspection/'+k))
for n,p in ([('West',[28,2.5,-10.5]),('East',[37.3,2.5,-10.8])]if a.north else[('West',[28,2.5,-3.5]),('East',[37.3,2.5,-3.8])]):
 key='TEMP_InspectionOnly_Warehouse_'+n;lights.append(dict(id=uid(key),name=key,parent=None,components=[dict(id=uid(key+'/Transform'),type='Transform',version=1,enabled=True,data=dict(position=p,rotation=[0,0,0,1],scale=[1,1,1])),dict(id=uid(key+'/PointLight'),type='PointLight',version=1,enabled=True,data=dict(color=[1,1,1],intensity=12,radius=7,castShadows=True,shadowAffectsFog=False,shadowAffectsGI=False))]))
addition=json.dumps(lights,indent=4)[1:-1].strip('\n');temporary=(text[:m.start()].rstrip()+',\n'+'\n'.join(m.group(1)+l for l in addition.splitlines())+text[m.start():]).encode('utf-8');plan=E/(a.name+'_plan.json');plan.write_text(json.dumps(dict(mode='preview',giMode='clipmapDDGI',endAfterAcceptedFrames=480,events=[],captures=[dict(afterAcceptedFrames=420,display=True,giViews=False)]),indent=2),'utf-8');env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env['FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE']=a.pose
try:
 assert scene.read_bytes()==original;scene.write_bytes(temporary);cmd=[sys.executable,str(F/'Tools/Rendering/TransparencyCapture/RunNativeProfile.py'),'--editor',str(W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'),'--engine',str(F),'--project',str(P),'--output',str(E/a.name),'--mode','editor','--timeout','180','--gi-event-plan',str(plan)];code=subprocess.call(cmd,env=env)
finally:
 assert scene.read_bytes()==temporary,'Concurrent scene edit requires merge of only the two inspection lights';scene.write_bytes(original);(E/(a.name+'_inspection_scope.json')).write_text(json.dumps(dict(scope='Static native material and mounting inspection with two temporary neutral point lights; not production-lighting acceptance',productionSceneSHA256=hashlib.sha256(original).hexdigest(),sceneRestoredExactly=scene.read_bytes()==original,temporaryLightsRemoved=True,movementVerification=False),indent=2),'utf-8')
raise SystemExit(code)
