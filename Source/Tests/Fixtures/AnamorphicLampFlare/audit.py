"""Freeze current sources and enumerate actual lamp/material/owner relationships."""
from pathlib import Path
import hashlib,json,subprocess,sys
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine'); F=W/'ForestEngine/ForestEngine'
P=W/'LightGoesOnSliceDemoProject'; E=W/'EngineDoc/07_Evidence/Rendering/AnamorphicLampFlare_20261206'
OWNER='01a24a3f-4c8e-7192-becf-5d0d30424400'
def sha(b):return hashlib.sha256(b).hexdigest()
def save(p,v):p.write_text(json.dumps(v,ensure_ascii=False,indent=2)+'\n','utf8')
def main():
 E.mkdir(parents=True,exist_ok=True)
 sys.path.insert(0,str(F/'Source/Tests/Fixtures/LightGoesOn/Shadow308'))
 from guard308 import inventory
 process=inventory(); save(E/'process_inventory_start.json',process)
 base=json.loads((E/'baseline.json').read_text('utf-8-sig'))
 scene=P/'Scenes/LightGoesOn.json'; raw=scene.read_bytes(); s=json.loads(raw)
 files={str(W/k):{'sha256':sha((W/k).read_bytes()),'bytes':(W/k).stat().st_size} for k in base['files']}
 for x in (W/'ForestEngine/.build/cmake-win/ForestEngine/Release').iterdir():
  if x.suffix.lower() in ('.exe','.dll'): files[str(x)]={'sha256':sha(x.read_bytes()),'bytes':x.stat().st_size}
 for d in ('Scripts','ProjectSettings'):
  for x in (P/d).rglob('*'):
   if x.is_file():files[str(x)]={'sha256':sha(x.read_bytes()),'bytes':x.stat().st_size}
 git=subprocess.run(['git','-c','safe.directory='+str(F),'status','--short'],cwd=F,capture_output=True,text=True,check=True)
 (E/'git_status_start.txt').write_text(git.stdout,'utf8')
 save(E/'current_baseline.json',dict(date='2026-12-06',type='Current source/scene/native artifacts',state='STATIC_AUDIT_NO_NATIVE_YET',owner=OWNER,scene=sha(raw),entityCount=len(s['entities']),files=files,settings=s['settings']))
 inputs=E/'Inputs';inputs.mkdir(exist_ok=True)
 if not (inputs/'LightGoesOn.json').exists():(inputs/'LightGoesOn.json').write_bytes(raw)
 meta={}
 for x in (P/'Assets').rglob('*.meta'):
  try:
   v=json.loads(x.read_text('utf-8-sig'));meta[v['guid']]=x.with_suffix('')
  except (KeyError,ValueError):pass
 entities={e['id']:e for e in s['entities']};rows=[]
 for e in s['entities']:
  comp={c['type']:c for c in e['components']}; light=next((c for c in e['components'] if c['type'] in ('PointLight','SpotLight','RectLight')),None)
  if not light:continue
  nearby=[];pos=comp.get('Transform',{}).get('data',{}).get('position',[0,0,0])
  for v in s['entities']:
   if v is e:continue
   cs={c['type']:c for c in v['components']};r=cs.get('ModelRenderer')
   if not r:continue
   mats=[]
   for ref in r['data'].get('materialOverrides',{}).values():
    path=meta.get(ref.get('guid'));data={}
    if path and path.is_file():
     try:data=json.loads(path.read_text('utf-8-sig'))
     except ValueError:pass
    params=data.get('parameters',{})
    if any('emiss' in k.lower() for k in params):mats.append(dict(guid=ref.get('guid'),path=str(path),emissive={k:v for k,v in params.items() if 'emiss' in k.lower()}))
   if not mats:continue
   p=cs.get('Transform',{}).get('data',{}).get('position',[0,0,0]);dist=sum((p[i]-pos[i])**2 for i in range(3))**.5
   if dist<7:nearby.append(dict(entity=v['name'],guid=v['id'],originDistance=dist,materials=mats))
  rows.append(dict(name=e['name'],guid=e['id'],lightType=light['type'],enabled=light['enabled'],light=light['data'],position=pos,scripts=[c['data'] for c in e['components'] if c['type']=='Script'],nearbyEmissiveOrigins=sorted(nearby,key=lambda a:a['originDistance'])[:10]))
 save(E/'lamp_inventory.json',dict(scope='Static material origins are candidates; mesh local offsets and actual native HDR still require inspection',lights=rows))
 coord=json.loads((E/'coordination.json').read_text('utf-8-sig'));coord.update(state='P0_CURRENT_SOURCE_AUDIT',ownerThreadId=OWNER)
 coord['nativeLease']['ownerThreadId']=OWNER;save(E/'coordination.json',coord)
 save(E/'status.json',dict(date='2026-12-06',owner=OWNER,state='P0_CURRENT_SOURCE_AUDIT',editorClosed=True,activeNativeProcesses=process,scene=sha(raw),entityCount=len(s['entities'])))
 print(json.dumps(dict(scene=sha(raw),entityCount=len(s['entities']),lights=len(rows),materials=len(meta),processes=process),ensure_ascii=False))
if __name__=='__main__':main()
