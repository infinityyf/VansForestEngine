"""Read-only current collider screen and waypoint planning through the specified south door."""
from pathlib import Path
import json,sys,heapq,math
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';F=Path(__file__).parent;E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnNativeSkeletonKimodo_20261208'
sys.path.insert(0,str(P/'SourceAssets/UserModelReplacement_20261207'));from asset_io import read,save,sha,qm
scene=read(P/'Scenes/LightGoesOn.json');by={e['id']:e for e in scene['entities']};meta={}
for path in (P/'Assets').rglob('*.meta'):
 try:meta[read(path)['guid']]=path.with_suffix('')
 except(KeyError,ValueError):pass
cache={};world={};triangles=[];owners=[]
def transform(e):
 if e['id']not in world:
  t=next(c['data']for c in e['components']if c['type']=='Transform');m=np.eye(4);m[:3,:3]=qm(t.get('rotation',[0,0,0,1]))@np.diag(t.get('scale',[1,1,1]));m[:3,3]=t.get('position',[0,0,0]);parent=e.get('parent');world[e['id']]=transform(by[parent['entityGuid']])@m if parent and parent.get('kind')=='entity'else m
 return world[e['id']]
for e in scene['entities']:
 c=next((c for c in e['components']if c['type']=='Physics'and c.get('enabled',True)),None)
 if not c:continue
 d=c['data']
 if d.get('bodyType','static')!='static'or d.get('isTrigger'):continue
 m=transform(e);tri=None
 if d.get('colliderType')=='mesh'and d.get('mesh')in meta:
  path=meta[d['mesh']]
  if path.suffix.lower()!='.obj':continue
  if path not in cache:
   v=[];f=[]
   for line in path.read_text('utf-8-sig').splitlines():
    if line.startswith('v '):v.append([float(x)for x in line.split()[1:4]])
    elif line.startswith('f '):
     ids=[int(x.split('/')[0])-1 for x in line.split()[1:]]
     for i in range(1,len(ids)-1):f.append([ids[0],ids[i],ids[i+1]])
   cache[path]=(np.array(v),np.array(f,int))
  v,f=cache[path]
  if not len(v):continue
  tri=(v@m[:3,:3].T+m[:3,3])[f]
 elif d.get('colliderType')=='box':
  v=np.array([[x,y,z]for x in [-1,1]for y in [-1,1]for z in [-1,1]])*d['boxExtents']+d.get('shapeOffset',[0,0,0]);v=v@m[:3,:3].T+m[:3,3];tri=v[np.array([[0,1,3],[0,3,2],[4,6,7],[4,7,5],[0,4,5],[0,5,1],[2,3,7],[2,7,6],[0,2,6],[0,6,4],[1,5,7],[1,7,3]])]
 if tri is None:continue
 lo=np.array([-.7,-.4,-12.5]);hi=np.array([25.,2.,5.5]);mask=np.all(tri.max(1)>=lo,axis=1)&np.all(tri.min(1)<=hi,axis=1);tri=tri[mask]
 if len(tri):triangles.append(tri);owners.append(dict(name=e['name'],triangles=len(tri)))
tri=np.concatenate(triangles);vertices=tri.reshape(-1,3);tree=BVHTree.FromPolygons([Vector(p)for p in vertices],np.arange(len(vertices)).reshape(-1,3).tolist(),all_triangles=True)
spacing=.12;x0=-.48;z0=-12.24;nx=211;nz=149;free=np.zeros((nx,nz),bool);height=np.zeros_like(free,float)
for i in range(nx):
 for k in range(nz):
  x,z=x0+i*spacing,z0+k*spacing;hit=tree.ray_cast(Vector((x,.30,z)),Vector((0,-1,0)),.7)
  if hit[0]is None:continue
  floor=hit[0].y;height[i,k]=floor
  if floor<-.2 or floor>.26:continue
  okay=True
  for y in np.linspace(floor+.36,floor+(.84 if 7.6<x<9.4 and -7.1<z<-3.9 else 1.44),8):
   near=tree.find_nearest(Vector((x,float(y),z)),.325)
   if near[0]is not None:okay=False;break
  free[i,k]=okay
def cell(p):return(round((p[0]-x0)/spacing),round((p[1]-z0)/spacing))
def point(c):return(x0+c[0]*spacing,z0+c[1]*spacing)
def closest(p):
 c=cell(p)
 if 0<=c[0]<nx and 0<=c[1]<nz and free[c]:return c
 choices=np.argwhere(free);idx=np.argmin(np.sum((choices-np.array(c))**2,axis=1));out=tuple(choices[idx]);assert np.linalg.norm(np.array(point(out))-p)<.6,(p,point(out));return out
def astar(a,b):
 start,end=closest(a),closest(b);queue=[(0,0,start)];distance={start:0};parent={}
 while queue:
  _,cost,node=heapq.heappop(queue)
  if node==end:
   path=[node]
   while node in parent:node=parent[node];path.append(node)
   return path[::-1]
  if cost>distance[node]+1e-9:continue
  for dx,dz in [(1,0),(-1,0),(0,1),(0,-1),(1,1),(-1,-1),(1,-1),(-1,1)]:
   nxt=(node[0]+dx,node[1]+dz)
   if not(0<=nxt[0]<nx and 0<=nxt[1]<nz)or not free[nxt]:continue
   if dx and dz and(not free[node[0]+dx,node[1]]or not free[node[0],node[1]+dz]):continue
   if abs(height[nxt]-height[node])>.25:continue
   new=cost+math.hypot(dx,dz)
   if new<distance.get(nxt,1e30):distance[nxt]=new;parent[nxt]=node;heapq.heappush(queue,(new+math.hypot(nxt[0]-end[0],nxt[1]-end[1]),new,nxt))
 raise RuntimeError('No screened capsule route '+str(a)+' -> '+str(b))
def clear(a,b):
 count=max(abs(a[0]-b[0]),abs(a[1]-b[1]))*3+1
 return all(free[tuple(np.rint(np.array(a)+(np.array(b)-a)*t).astype(int))]for t in np.linspace(0,1,count))
np.savez_compressed(E/'entry_route_grid.npz',free=free,height=height,x0=x0,z0=z0,spacing=spacing)
for p in [(1.125,.6,0),(8.5,1.,-5.5),(8.5,1.,-4.),(8.5,1.,-7.)]:
 near=tree.find_nearest(Vector(p)); idx=near[2];offset=0
 for owner in owners:
  if offset<=idx<offset+owner['triangles']:print('BLOCKER',p,owner['name'],list(near[0]),near[3],flush=True);break
  offset+=owner['triangles']
anchors=[(1.125,1.2),(1.125,-1.3),(2.0,-2.4),(7.6,-5.5),(9.1,-5.5),(15.0,-3.6),(17.7,-3.7),(23.5,-5.2),(23.5,-10.6)]
segments=[];route=[[1.125,1.2]]
for a,b in zip(anchors,anchors[1:]):
 
 if a==(1.125,1.2) and b==(1.125,-1.3):
  route.append(list(b));segments.append(dict(start=a,end=b,waypoints=[list(a),list(b)],basis='Prior accepted native PhysicalDoor passage'));continue
 path=astar(a,b);short=[path[0]];i=0
 while i<len(path)-1:
  j=len(path)-1
  while j>i+1 and not clear(path[i],path[j]):j-=1
  short.append(path[j]);i=j
 values=[list(map(float,point(c)))for c in short];segments.append(dict(start=a,end=b,waypoints=values));route.extend(values[1:]);print('ENTRY_ROUTE_SEGMENT',a,b,values,flush=True)
route.append([29.85,-10.65]);save(F/'entry_route.json',dict(date='2026-12-08',type='read-only collider-screened fixture waypoints; native traversal required',sceneSha256=sha(P/'Scenes/LightGoesOn.json'),viaSouthDoor='7e3b5987-59a3-569b-b162-11d642470439',spacing=spacing,triangleCount=len(tri),limitations=['OBJ meshes and boxes only; dynamic south door excluded as physically pushable','Grid capsule screen is not native passage acceptance'],anchors=anchors,segments=segments,waypoints=route));save(E/'entry_route_screen.json',read(F/'entry_route.json'));np.savez_compressed(E/'entry_route_grid.npz',free=free,height=height,x0=x0,z0=z0,spacing=spacing);print('ENTRY_ROUTE_READY',len(route),flush=True)
