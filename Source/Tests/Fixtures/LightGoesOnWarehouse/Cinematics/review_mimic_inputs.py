"""Read-only review of the staged mimic payload. Run in the sole project before release."""
from pathlib import Path as P
import json, hashlib, struct, subprocess, re
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
m=P('SourceAssets/WarehouseEnemy_20261205/Mimic')
payload=m/'payload'
scene=P('Scenes/LightGoesOn.json')
assert sha(scene)=='324d116a10afe7e09260e6abe2fed808e3eca6d1f2305db6338313a1460c4fbc','Reconcile scene before reviewing'
live=read(scene)['entities']
add=read(m/'add-entities.json')
ids=lambda rows:[x['id'] for e in rows for x in [e,*e['components']]]
assert len(set(ids(add)))==len(ids(add)) and not set(ids(add))&set(ids(live))
assert not {e['name'] for e in live}&{e['name'] for e in add}
parents={e['id']:e['name'] for e in live}
assets={};existing={}
for p in payload.glob('*.meta'):
 g=read(p)['guid'];assert g not in assets and p.with_suffix('').is_file()
 assets[g]=p.with_suffix('')
assert len(list(payload.iterdir()))==2*len(assets)
for p in P('Assets').rglob('*.meta'):
 hit=re.search(rb'"guid"\s*:\s*"([^"]+)"',p.read_bytes()[:4096])
 if hit:existing.setdefault(hit[1].decode(),[]).append(str(p))
assert not set(existing)&set(assets)
assert not (P('Scripts')/'palm_disassembly.lua').exists()
for p in assets.values():assert not (P('Assets/HandCombat/Mimic')/p.name).exists()
result=[]
for e in add:
 name=e['name'];parent=parents[e['parent']['entityGuid']]
 assert parent==('WH_G2' if name=='MimicOutlet' else 'U01_FiberHost_TownJacket')
 comps={x['type']:x for x in e['components']}
 a=comps['Animation'];r=comps['ModelRenderer']
 assert a['enabled'] and r['enabled']==(name=='MimicOutlet')
 a=a['data'];r=r['data']
 model=r['model']['guid'];rig=a['rig']['guid']
 assert read(assets[rig])['skeletonGuid']==model
 animator=read(assets[a['animator']['guid']])
 assert animator['animationRigGuid']==rig and any(s['id']=='performance' for s in animator['slots'])
 assert {x['name'] for x in animator['clips']}==({'Release'} if name=='MimicOutlet' else {'Release','Residue'})
 for clip in animator['clips']:
  ref=clip['asset'];assert ref['pathHint']=='Assets/HandCombat/Mimic/'+assets[ref['guid']].name
 for ref in r['materialOverrides'].values():
  g=ref['guid'];assert g in assets or len(existing.get(g,[]))==1,g
 raw=assets[model].read_bytes();assert raw[:4]==b'glTF'
 glb=json.loads(raw[20:20+struct.unpack_from('<I',raw,12)[0]])
 assert glb['skins'] and all('JOINTS_0' in part['attributes'] and 'WEIGHTS_0' in part['attributes'] for mesh in glb['meshes'] for part in mesh['primitives'])
 bones={glb['nodes'][i].get('name') for skin in glb['skins'] for i in skin['joints']}
 needed={'MimicOutlet':{'Lead_003'},'MimicCoat':{'Pleat_150','Sleeve_l_031'},'MimicThreads':{'Draw0_008','Draw1_008','Draw4_008','Draw6_008','Load3_000','Cuff_l0_004','Shin_r1_005'}}[name]
 assert needed<=bones,needed-bones
 result.append(dict(name=name,parent=parent,bones=len(bones),renderInitially=next(x['enabled'] for x in e['components'] if x['type']=='ModelRenderer'),meshGroup=a['mesh_group'],meshNames=[x.get('name') for x in glb['meshes']]))
for name in ['actor-alias.patch','encounter.patch']:
 subprocess.run(['git','apply','--check',str(m/name)],check=True)
subprocess.run(['../.scratch/FixtureArea263/lua.exe','-'],input=b"assert(loadfile('SourceAssets/WarehouseEnemy_20261205/Mimic/Scripts/palm_disassembly.lua'))",check=True)
paths=[*payload.iterdir(),m/'Scripts/palm_disassembly.lua',m/'actor-alias.patch',m/'encounter.patch',m/'add-entities.json',scene]
a=read(m/'manifest.json')
for key in ['base','dependencies']:
 for path,digest in a[key].items():assert sha(P(path))==digest,path
for path,digest in a['patches'].items():assert sha(m/path)==digest
for path,digest in a['add'].items():
 src=m/path if path.startswith('Scripts/') else payload/P(path).name
 assert not P(path).exists() and sha(src)==digest,path
assert sha(m/a['scene']['append'])==a['scene']['sha256']
b=P('SourceAssets/WarehouseInteraction_20261205/LeftContactCandidate')
hand=read(b/'freeze.json')
for x in hand['files']:
 path=x['path'];assert sha(P(path))==x['baseSHA256'] and sha(b/'Candidate'/path)==x['sha256'],path
patch=b/hand['ownerContextPatch']['path']
assert sha(patch)==hand['ownerContextPatch']['sha256']
subprocess.run(['git','apply','--check',str(patch)],check=True)
c=read(P('SourceAssets/WarehouseSequence_20261205/StoryResponse/hashes.json'))
groups=[set(a['base'])|set(a['add']),{x['path']for x in hand['files']},set(c['before'])]
assert sum(map(len,groups))==len(set.union(*groups))
paths.extend([m/'manifest.json',b/'freeze.json',patch])
print(json.dumps(dict(status='frozen_static_only',distinctTargets=list(map(len,groups)),entities=result,newIds=len(ids(add)),newAssets=len(assets),hashes={str(p):sha(p) for p in paths}),indent=2))
