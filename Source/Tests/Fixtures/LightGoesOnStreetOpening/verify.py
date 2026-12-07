"""Read-only production fingerprint and inverse byte-delta check after the Editor exits."""
from pathlib import Path
import hashlib,json,struct,sys,re
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';D=W/'DemoHall2Project'
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnStreetOpening_20261206'
F=Path(__file__).resolve().parent
def sha(b):return hashlib.sha256(b).hexdigest()
def read(p):return json.loads(p.read_bytes())
scene=P/'Scenes/LightGoesOn.json';b=scene.read_bytes();doc=json.loads(b);es=doc['entities']
assert len(es)==1305 and not (P/'Scripts/StreetReview.lua').exists()
assert read(P/'ForestProject.json')['defaultScene']=='Scenes/LightGoesOn.json'
assert len({e['id'] for e in es})==len(es)
assert sum(c['type']=='Camera' for e in es for c in e['components'])==1
assert sum(e['name']=='SurvivalCharacter' for e in es)==1
assert all(e['name'].startswith('Arrival_') for e in es[1283:])
assert all(c['type'] in ('Transform','ModelRenderer','Physics','PointLight') for e in es[1283:] for c in e['components'])
i=b.rindex(b',\n    {',0,b.index(es[1283]['id'].encode()))
v=b[:i]+b[b.rindex(b'\r\n  ]'):]
i=v.rindex(b',\n        {',0,v.index(b'"RuntimeStartGame"'))
v=v[:i]+v[v.index(b'\r\n      ]',i):]
v=v.replace(b'"streetArrival": true,\r\n              ',b'',1)
i=v.index(b'4.65',v.index(b'efd562d8-7bad-49eb-b183-122c98d195dd'));j=v.index(b'1.62',i)+4
v=v[:i]+b'24.15,\r\n              0.04,\r\n              -10.45'+v[j:]
assert sha(v)=='1cf374e78547800ba6b04acaf2788dbfb8a50588a00c3fdfaa4eb24ad425713d'
car=[p for k in ['Models','Materials','Textures'] for p in (P/'Assets'/k/'SUV').glob('*') if p.is_file()]
for p in car:assert p.read_bytes()==(D/p.relative_to(P)).read_bytes(),p
index={read(p)['guid']:p.with_suffix('') for p in car if p.suffix=='.meta'}
seen=set()
def refs(v):
 if isinstance(v,list):
  for x in v:refs(x)
 elif isinstance(v,dict):
  if 'guid' in v and v['guid'] not in seen:
   guid=v['guid'];seen.add(guid);p=index[guid]
   if p.suffix=='.mat':refs(read(p)['textures'])
  for x in v.values():refs(x)
refs(es[1283:]);assert seen==set(index)
wheels={}
for p in car:
 if p.name.startswith('SUV_Wheel_') and p.suffix=='.glb':
  with p.open('rb') as h:
   h.seek(12);n,t=struct.unpack('<II',h.read(8));g=json.loads(h.read(n))
  y=min(g['accessors'][a['attributes']['POSITION']]['min'][1] for m in g['meshes'] for a in m['primitives'])
  wheels[p.stem]=dict(meshMinY=y,roadGapMeters=y-.163+.14)
assert len(wheels)==4 and max(abs(x['roadGapMeters']) for x in wheels.values())<.005
ui=read(P/'Assets/UI/StartGame.vui.json')
assert [(x['source'],x['event'],x['action']) for x in ui['events']]==[('BtnStartGame','Click','ui.start_game')]
exe=W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
files=car+list((P/'Assets/UI').glob('StartGame*'))+list((P/'Scripts').glob('*.lua'))+[exe,scene,P/'ForestProject.json',P/'Tools/OpenEditor.ps1',P/'Tools/InstallStreetOpening.py']+[x for x in F.iterdir() if x.is_file()]
hashes={x.relative_to(W).as_posix():sha(x.read_bytes()) for x in files}
prev=read(E.parent/'LightGoesOnWarehouseImplementation_20261205/Cinematics/Stage4Native56/inputs.json')['before']
changed=[]
for k,h in prev.items():
 p=Path(k)
 if P not in p.parents:continue
 if not p.exists() or sha(p.read_bytes())!=h:changed.append(str(p.relative_to(P)))
report=dict(date='2026-12-06',type='Street opening release identity',scope='Official Release Editor Play only',supersedes='2026-12-04 offline opening proposal',scene=sha(b),entities=len(es),inverse=sha(v),inverseBytes=len(v),sceneDeltaBytes=len(b)-len(v),carAssets=len(index),carBytesWithMeta=sum(x.stat().st_size for x in car),wheels=wheels,changedFromNative56=changed,hashes=hashes)
for name in sys.argv[1:]:
 run=read(E/name/'run.json')
 assert run['scene']==sha(b) and run['restored'] and run['editorClosed'] and run['exit']==run['captureExit']==0
 assert all(sha((P/'Scripts'/k).read_bytes())==h for k,h in run['scripts'].items())
report['matchedRuns']=sys.argv[1:]
(E/'freeze.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n','utf8')
print({k:v for k,v in report.items() if k!='hashes'})
