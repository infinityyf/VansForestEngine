"""读取正式场景与局部门候选，冻结同一门洞的真实碰撞，供 PhysX/CCT 合同使用。"""
from pathlib import Path
import importlib.util,json,numpy as np,hashlib
W=Path(__file__).resolve().parents[7]
P=W/'LightGoesOnSliceDemoProject';R=W/'.scratch/PhysicalDoor20261208/Candidate'
spec=importlib.util.spec_from_file_location('doorprep',P/'Tools/PhysicalDoor/PrepareDoor.py');M=importlib.util.module_from_spec(spec);spec.loader.exec_module(M)
scene=M.read(R/'Scenes/LightGoesOn.json');by={e['id']:e for e in scene['entities']};meta={}
for base in [P,R]:
 for f in (base/'Assets').rglob('*.meta'):
  try:meta[M.read(f)['guid']]=f.with_suffix('')
  except (KeyError,ValueError):pass
def matrix(e):
 t=M.comp(e,'Transform')['data'];x,y,z,w=t['rotation'];q=np.array([x,y,z,w],dtype=float);q/=np.linalg.norm(q);x,y,z,w=q
 a=np.eye(4);a[:3,:3]=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])@np.diag(t['scale']);a[:3,3]=t['position']
 return matrix(by[e['parent']['entityGuid']])@a if e.get('parent')else a
positions=[];records=[];roiLo=np.array([-.05,-.6,-1.6]);roiHi=np.array([2.2,2.5,1.6])
for e in scene['entities']:
 c=next((c for c in e['components']if c['type']=='Physics' and c.get('enabled',True)),None)
 if not c or c['data'].get('bodyType','static')!='static' or c['data'].get('isTrigger'):continue
 d=c['data'];mat=matrix(e);source=None
 if d.get('colliderType')=='mesh' and d.get('mesh') in meta:
  p=meta[d['mesh']]
  if p.suffix!='.obj':continue
  a=M.Mesh(p);tri=a.v[a.f[:,:,0]]@mat[:3,:3].T+mat[:3,3];source=str(p)
 elif d.get('colliderType')=='box':
  ex=np.array(d['boxExtents']);off=np.array(d.get('shapeOffset',[0,0,0]));v=np.array([[x,y,z]for x in [-1,1]for y in [-1,1]for z in [-1,1]])*ex+off;v=v@mat[:3,:3].T+mat[:3,3]
  ix=[[0,1,3],[0,3,2],[4,6,7],[4,7,5],[0,4,5],[0,5,1],[2,3,7],[2,7,6],[0,2,6],[0,6,4],[1,5,7],[1,7,3]];tri=v[ix]
 else:continue
 mask=np.all(tri.max(1)>=roiLo,axis=1)&np.all(tri.min(1)<=roiHi,axis=1)&(np.linalg.norm(np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0]),axis=1)>1.e-10)
 if mask.any():positions.extend(tri[mask].reshape(-1,3).tolist());records.append({'entity':e['id'],'name':e['name'],'triangles':int(mask.sum()),'source':source})
door=next(e for e in scene['entities']if e['name']=='K19_SouthDoor_PhysicalLeaf')
data={'date':'2026-12-08','status':'Frozen current doorway collision input; not standalone native acceptance','door':door,'positions':np.array(positions).flatten().tolist(),'indices':list(range(len(positions))),'colliders':records,'characterX':1.125}
M.save(Path(__file__).parent/'DoorwayGeometry.json',data)
print(json.dumps({'triangles':len(positions)//3,'colliders':[(r['name'],r['triangles'])for r in records]}))
