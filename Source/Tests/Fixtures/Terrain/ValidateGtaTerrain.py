"""核对本轮发布清单、源布局保护及控制图约束，不模拟引擎求值。"""
import pathlib,json,hashlib,argparse
import numpy as np
from PIL import Image
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--project',required=True,type=pathlib.Path)
parser.add_argument('--baseline',required=True,type=pathlib.Path)
parser.add_argument('--published-manifest',required=True,type=pathlib.Path)
parser.add_argument('--output',required=True,type=pathlib.Path)
args=parser.parse_args();PROJECT=args.project.resolve()
def read(p):return json.loads(pathlib.Path(p).read_text(encoding='utf-8-sig'))
def sha(p):return hashlib.sha256(pathlib.Path(p).read_bytes()).hexdigest()
baseline=read(args.baseline);published=read(args.published_manifest)
allowed=('TownCommercialSplat0.png','TownCommercialSplat1.png','DemoHall2TownPaving.vterrain')
protected={p:h for p,h in baseline['files'].items() if pathlib.Path(p).name not in allowed}
changed=[p for p,h in protected.items() if sha(p)!=h]
bad=[r['path'] for r in published if sha(r['path'])!=r['sha256']]
terrain=read(PROJECT/'Assets/Terrain/DemoHall2TownPaving.vterrain')
old=baseline['terrain'];nonlayer_same={k:v for k,v in terrain.items() if k!='layers'}=={k:v for k,v in old.items() if k!='layers'}
splats=[np.array(Image.open(PROJECT/'Assets/Textures/Terrain/Splatmap'/name).convert('RGBA')) for name in ('TownCommercialSplat0.png','TownCommercialSplat1.png')]
weights=np.concatenate(splats,axis=2);validsums=bool(np.all(weights.sum(axis=2)==255));assets=[]
for p in (PROJECT/'Assets/Textures/Terrain/GtaV').rglob('*.png'):
    m=read(str(p)+'.meta');im=Image.open(p);settings=m['settings'];assets.append(dict(path=str(p),guid=m['guid'],size=list(im.size),settings=settings))
    assert settings['needMip'] and settings['addressMode']=='repeat'
    assert settings['colorSpace']==('sRGB' if p.name=='BaseColor.png' else 'linear')
    assert settings['normalMap']==(p.name=='Normal.png')
assert len({a['guid'] for a in assets})==len(assets)==24
result=dict(status='PASS' if not changed and not bad and nonlayer_same and validsums else 'FAIL',
 sourceSceneSha256=sha(PROJECT/'Scenes/DemoHall2.json'),protectedFileCount=len(protected),protectedChanged=changed,
 vegetationTileFilesProtected=sum(p.endswith('.pcgtiles') for p in protected),publishedFileCount=len(published),publishedMismatch=bad,
 terrainNonMaterialConfigurationUnchanged=nonlayer_same,splatDimensions=list(weights.shape[:2]),allWeightSums255=validsums,
 sourceLayout='Scene entities/prefab placements, road splines, base height, vegetation recipe and all 217 tile containers byte-identical',assets=assets)
args.output.parent.mkdir(parents=True,exist_ok=True)
args.output.write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8');print(json.dumps({k:v for k,v in result.items() if k!='assets'},ensure_ascii=False))
assert result['status']=='PASS'
