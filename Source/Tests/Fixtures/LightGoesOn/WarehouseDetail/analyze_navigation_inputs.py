"""Estimate per-tile raster contributors from authored static collision meshes; no scene writes."""
from pathlib import Path
import json, numpy as np
W=Path('D:/WorkSpace/ForestEngine'); S=W/'LightGoesOnSliceDemoProject/SourceAssets/WarehouseDetail_20261211'; E=W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnWarehouseDetail_20261211'
import sys
sys.path.insert(0,str(S));ns={'__name__':'nav_analysis'}
exec(compile((S/'collision_inventory.py').read_text('utf-8').split('regions=')[0],str(S/'collision_inventory.py'),'exec'),ns)
world,geometry=ns['world'],ns['geometry']; rows=[];tiles={}
for e in ns['scene']['entities']:
 for c in e['components']:
  if c['type']!='Physics':continue
  d=c['data']
  if d.get('isTrigger') or d.get('bodyType')!='static' or d.get('colliderType')!='mesh':continue
  t=geometry(d['mesh']);m=world(e);t=(t@m[:3,:3].T)+m[:3,3];lo=t.min(1)[:,[0,2]];hi=t.max(1)[:,[0,2]];bounds=[lo.min(0),hi.max(0)];contrib={}
  for x in range(int(np.floor((bounds[0][0]-.6)/6.4)),int(np.floor((bounds[1][0]+.6)/6.4))+1):
   for z in range(int(np.floor((bounds[0][1]-.6)/6.4)),int(np.floor((bounds[1][1]+.6)/6.4))+1):
    a=np.array([x,z])*6.4-.6;b=np.array([x+1,z+1])*6.4+.6;valid=np.all(hi>=a,1)&np.all(lo<=b,1)
    if not valid.any():continue
    n=int(np.prod(np.ceil(np.maximum(0,np.minimum(hi[valid],b)-np.maximum(lo[valid],a))/.1+2),axis=1).sum());key=f'{x},{z}';contrib[key]=n;tiles[key]=tiles.get(key,0)+n
  rows.append(dict(entityId=e['id'],name=e['name'],triangles=len(t),bounds=[a.tolist()for a in bounds],tileSpans=contrib))
worst=sorted(tiles,key=tiles.get,reverse=True)[:5];report=dict(scope='Approximate authored mesh raster upper bounds, not native cooked shape telemetry; 0.1m cells, 6.4m tiles, 0.6m border',worstTiles=[dict(tile=k,spans=tiles[k],rasterEstimateMiB=tiles[k]*384/1048576,contributors=sorted([dict(name=r['name'],triangles=r['triangles'],spans=r['tileSpans'].get(k,0))for r in rows if k in r['tileSpans']],key=lambda r:r['spans'],reverse=True)[:15])for k in worst],rows=rows)
(E/'navigation_input_analysis.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),'utf-8');print(json.dumps(report['worstTiles'][:2],ensure_ascii=True,indent=2))
