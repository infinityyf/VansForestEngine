from pathlib import Path
import argparse,json,re,hashlib,datetime
import numpy as np
from PIL import Image
p=argparse.ArgumentParser();p.add_argument('--project',type=Path,required=True);p.add_argument('--output',type=Path,required=True);args=p.parse_args()
root=args.project.resolve();work=root.parent
def read(p):return json.loads(p.read_text('utf-8-sig'))
index={};duplicates=[]
for f in (root/'Assets').rglob('*.meta'):
    g=read(f)['guid']
    if g in index:duplicates.append(g)
    index[g]=Path(str(f)[:-5]);assert index[g].is_file(),f
engine={read(f)['guid']for f in (work/'ForestEngine/ForestEngine/EngineAssets').rglob('*.meta')}
scene=read(root/'Scenes/LightGoesOn.json');ids={e['id']for e in scene['entities']};components={c['id']for e in scene['entities']for c in e['components']}
errors=[]
def check(v,path='scene'):
    if isinstance(v,list):
        for i,x in enumerate(v):check(x,path+'/'+str(i))
    elif isinstance(v,dict):
        if v.get('domain')=='SceneEntity'and v.get('guid')not in ids:errors.append(path+' missing entity')
        if v.get('kind')in ['bone','socket','entity']:
            if v.get('entityGuid')not in ids:errors.append(path+' missing parent')
            if 'animationComponentGuid'in v and v['animationComponentGuid']not in components:errors.append(path+' missing parent animation')
        if (set(v)<= {'guid','pathHint'}or v.get('domain')=='ProjectAsset')and v.get('guid'):
            if v['guid']not in index and v['guid']not in engine:errors.append(path+' missing asset '+v['guid'])
        for k,x in v.items():
            if isinstance(x,(dict,list)):check(x,path+'/'+k)
check(scene)
script_count=0
for e in scene['entities']:
    for c in e['components']:
        assert c['type']!='HairPhysics','Dynamic hair was migrated'
        if c['type']=='Script'and c['enabled']:
            script_count+=1;assert(root/c['data']['path']).is_file(),c['data']['path']
assert not duplicates,duplicates
assert not errors,errors
manifest=read(root/'Tools/scene_manifest.json');assert manifest['sourceNodes']==636 and len(manifest['batches'])==50
terrain=index[scene['settings']['terrain']['asset']['guid']];t=read(terrain)
image=np.asarray(Image.open(index[t['heightmap']['guid']])).astype(float)
h,w=image.shape;samples=[]
for x,z in [(0,0),(24,-10),(30,-12),(38,-10)]:
    px=min(w-1,max(0,int((x/t['terrainSize']+.5)*w)));py=min(h-1,max(0,int((z/t['terrainSize']+.5)*h)))
    y=float(image[py,px]/65535*t['maxHeight']+t['heightOffset']);assert abs(y+.22)<.001;samples.append([x,y,z])
street_samples=[]
for x,z in [(-50,6),(-35,12),(0,13),(20,13)]:
    px=min(w-1,max(0,int((x/t['terrainSize']+.5)*w)));py=min(h-1,max(0,int((z/t['terrainSize']+.5)*h)))
    y=float(image[py,px]/65535*t['maxHeight']+t['heightOffset'])
    # 原道路顶面-0.14m，地形细节允许+0.04m；仍需留下可见净空。
    assert y+.04<-.14,(x,z,'terrain protrudes through authored road',y)
    street_samples.append([x,y,z])
report=dict(status='PASS',date=datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8))).date().isoformat(),scope='author references, files, terrain clearance, layout counts; not runtime acceptance',
    projectAssets=len(index),sceneEntities=len(ids),enabledScripts=script_count,sourceNodes=636,sourceMaterials=50,terrainSamples=samples,streetTerrainSamples=street_samples,
    noDynamicHair=True,sceneSHA256=hashlib.sha256((root/'Scenes/LightGoesOn.json').read_bytes()).hexdigest())
args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report))
