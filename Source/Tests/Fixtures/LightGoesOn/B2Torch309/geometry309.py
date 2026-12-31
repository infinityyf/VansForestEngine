"""只读正式项目OBJ/Scene，离线核相机与射线；输出仅在本候选目录。"""
from pathlib import Path
import argparse,hashlib,json,math
import numpy as np
ROOT=Path(__file__).resolve().parent
def load(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(name,value):(ROOT/name).write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
def rotation(q):
 x,y,z,w=q
 return np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])
def obj(path):
 v=[];f=[]
 for line in path.read_text('utf-8',errors='strict').splitlines():
  if line.startswith('v '):v.append([float(x)for x in line.split()[1:4]])
  elif line.startswith('f '):
   q=[int(x.split('/')[0])-1 for x in line.split()[1:]]
   for i in range(1,len(q)-1):f.append([q[0],q[i],q[i+1]])
 return np.array(v,float),np.array(f,np.int32)
def ray(o,end,meshes,half=True):
 o=np.array(o,float);d=np.array(end,float)-o;length=float(np.linalg.norm(d));hits=[]
 for m in meshes:
  if m['transparent']:continue
  if np.any(m['max']<np.minimum(o,end)-.001)or np.any(m['min']>np.maximum(o,end)+.001):continue
  tri=m['half'if half else'tri'];a=tri[:,0];b=tri[:,1]-a;c=tri[:,2]-a
  h=np.cross(d,c);det=np.einsum('ij,ij->i',b,h);inv=np.divide(1,det,out=np.zeros_like(det),where=abs(det)>1e-10)
  s=o-a;u=inv*np.einsum('ij,ij->i',s,h);q=np.cross(s,b);v=inv*np.einsum('ij,j->i',q,d);t=inv*np.einsum('ij,ij->i',c,q)
  mask=(u>=-1e-7)&(v>=-1e-7)&(u+v<=1+1e-7)&(t>1e-6)&(t<=1.00001)
  if mask.any():
   index=int(np.where(mask)[0][np.argmin(t[mask])]);f=float(t[index]);hits.append(dict(entity=m['name'],guid=m['id'],distanceMeters=f*length,fraction=f,point=(o+d*f).tolist(),material=m['material']))
 return sorted(hits,key=lambda h:h['fraction'])
def focus_ray(position,intended,tags,meshes):
 # 原229若干点在泵壳空腔/衣领开口或账页缝隙，不能把空射线当可读。
 # 只在意图点周围.18m内选择最近真实三角表面；保留被遮挡的首选和最终目标。
 candidates=[];intended=np.array(intended,float);position=np.array(position,float)
 for m in meshes:
  if not any(tag in m['name']for tag in tags):continue
  centers=m['half'].mean(axis=1);dist=np.linalg.norm(centers-intended,axis=1);order=np.argsort(dist)[:16]
  for i in order:
   if dist[i]<=.18:candidates.append((float(dist[i]),centers[i],m['name']))
 candidates.sort(key=lambda x:x[0]);attempts=[]
 for dist,point,name in candidates[:24]:
  end=point+(point-position)*.001;hits=ray(position,end,meshes);first=hits[0]if hits else None
  row=dict(target=point.tolist(),expectedEntityTags=tags,intendedTarget=intended.tolist(),surfaceSelectedFrom=name,surfaceOffsetMeters=dist,firstOpaque=first,visibleTargetGroup=bool(first and any(tag in first['entity']for tag in tags)))
  attempts.append(row)
  if row['visibleTargetGroup']:
   h32=ray(position,end,meshes,False);row['firstOpaqueFloat32']=h32[0]if h32 else None;row['nearbyBlockedAttempts']=[dict(entity=x['firstOpaque']['entity']if x['firstOpaque']else None,target=x['target'])for x in attempts[:-1]];return row
 if attempts:
  row=attempts[0];row['nearbySurfaceAttempts']=len(attempts);return row
 return dict(intendedTarget=intended.tolist(),expectedEntityTags=tags,firstOpaque=None,visibleTargetGroup=False,error='No actual target surface within .18m')
def nearest(o,meshes):
 o=np.array(o,float);best=(float('inf'),None)
 for m in meshes:
  if m['transparent']:continue
  t=m['half'];a=t[:,0];ab=t[:,1]-a;ac=t[:,2]-a;n=np.cross(ab,ac);nn=np.einsum('ij,ij->i',n,n)
  ap=o-a;dot=np.einsum('ij,ij->i',ap,n);projected=o-n*np.divide(dot,nn,out=np.zeros_like(dot),where=nn>1e-12)[:,None]
  v=projected-a;bb=np.einsum('ij,ij->i',ab,ab);cc=np.einsum('ij,ij->i',ac,ac);bc=np.einsum('ij,ij->i',ab,ac);vb=np.einsum('ij,ij->i',v,ab);vc=np.einsum('ij,ij->i',v,ac);den=bb*cc-bc*bc
  u=np.divide(vb*cc-vc*bc,den,out=np.zeros_like(den),where=abs(den)>1e-12);w=np.divide(vc*bb-vb*bc,den,out=np.zeros_like(den),where=abs(den)>1e-12)
  inside=(u>=0)&(w>=0)&(u+w<=1)&(nn>1e-12)
  ds=np.where(inside,np.divide(dot*dot,nn,out=np.full_like(dot,np.inf),where=nn>1e-12),np.inf)
  for start,end in [(t[:,0],t[:,1]),(t[:,1],t[:,2]),(t[:,2],t[:,0])]:
   e=end-start;ee=np.einsum('ij,ij->i',e,e);alpha=np.clip(np.divide(np.einsum('ij,ij->i',o-start,e),ee,out=np.zeros_like(ee),where=ee>1e-12),0,1)
   diff=o-(start+e*alpha[:,None]);ds=np.minimum(ds,np.einsum('ij,ij->i',diff,diff))
  distance=float(np.sqrt(ds.min()))
  if distance<best[0]:best=(distance,m['name'])
 return dict(distanceMeters=best[0],entity=best[1])

def collect(project):
 s=load(project/'Scenes/LightGoesOn.json');by={e['id']:e for e in s['entities']};index={};cache={};inputs={}
 for p in (project/'Assets').rglob('*.meta'):
  try:index[load(p).get('guid')]=p.with_suffix('')
  except (ValueError,KeyError):pass
 def world(e):
  t=next((c['data']for c in e['components']if c['type']=='Transform'),{});m=np.eye(4);m[:3,:3]=rotation(t.get('rotation',[0,0,0,1]))@np.diag(t.get('scale',[1,1,1]));m[:3,3]=t.get('position',[0,0,0]);pa=e.get('parent')or{}
  if pa.get('kind')in ['bone','socket']:return None
  pid=pa.get('entityGuid')
  if pid not in by:return m
  parent=world(by[pid]);return parent@m if parent is not None else None
 def read(p,m):
  if p not in cache:cache[p]=obj(p)
  v,f=cache[p];inputs[str(p.relative_to(project))]=sha(p);w=v@m[:3,:3].T+m[:3,3];return w,f
 render=[];physics=[]
 for e in s['entities']:
  m=world(e)
  if m is None:continue
  for c in e['components']:
   if not c.get('enabled',True):continue
   d=c['data'];p=None
   if c['type']=='ModelRenderer':p=index.get(d.get('model',{}).get('guid'))
   elif c['type']=='Physics'and not d.get('isTrigger')and d.get('bodyType')=='static'and d.get('colliderType')=='mesh':p=index.get(d.get('mesh'))
   if not p or p.suffix.lower()!='.obj':continue
   v,f=read(p,m)
   if not len(f)or v[:,0].max()<-.5 or v[:,0].min()>8.5 or v[:,2].max()<-7 or v[:,2].min()>4.5:continue
   # 收集B2局部三角，避免大合批包含整个街区；不改变源网格。
   tri=v[f];sel=(tri[:,:,0].max(1)>=-.5)&(tri[:,:,0].min(1)<=8.5)&(tri[:,:,2].max(1)>=-7)&(tri[:,:,2].min(1)<=4.5)
   tri=tri[sel]
   if not len(tri):continue
   row=dict(name=e['name'],id=e['id'],component=c['id'],tri=tri,half=tri.astype(np.float16).astype(float),min=tri.min((0,1)),max=tri.max((0,1)),path=str(p.relative_to(project)),transparent=False,material='')
   if c['type']=='ModelRenderer':
    bindings=d.get('submeshMaterialOverrides')or d.get('materialOverrides',{});mp=next((index.get(x.get('guid'))for x in bindings.values()if isinstance(x,dict)),None)
    mat=load(mp)if mp else {};row['material']=mat.get('shader',{}).get('guid','');row['transparent']=row['material']=='67ae9e05-f588-5c38-adfe-d39618b45efe';row['castShadows']=d.get('castShadows',True);row['materialPath']=str(mp.relative_to(project))if mp else None
    if mp:inputs[str(mp.relative_to(project))]=sha(mp)
    render.append(row)
   else:physics.append(row)
 return s,render,physics,inputs
