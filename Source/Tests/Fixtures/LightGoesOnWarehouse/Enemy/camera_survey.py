"""离线按当前作者网格/父变换筛观察机位；结果仍须原生画面确认。"""
from pathlib import Path
import json,math
import numpy as np
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Enemy'
def matrix(t):
 x,y,z,w=t['rotation'];m=np.eye(4)
 m[:3,:3]=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],
 [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])@np.diag(t['scale'])
 m[:3,3]=t['position'];return m
def main():
 scene=json.loads((P/'Scenes/LightGoesOn.json').read_bytes());entities={e['id']:e for e in scene['entities']};world={}
 def transform(e):
  if e['id']in world:return world[e['id']]
  parent=e.get('parent');m=matrix(next(c['data']for c in e['components']if c['type']=='Transform'))
  if parent:
   if parent['kind']!='entity':return None
   base=transform(entities[parent['entityGuid']])
   if base is None:return None
   m=base@m
  world[e['id']]=m;return m
 ids={c['data']['model']['guid']for e in entities.values()for c in e['components']if c['type']=='ModelRenderer'and c.get('enabled',True)}
 paths={}
 for f in (P/'Assets').rglob('*.obj.meta'):
  j=json.loads(f.read_bytes())
  if j.get('guid')in ids:paths[j['guid']]=(Path(str(f)[:-5]),j.get('settings',{}).get('scaleFactor',1))
 cache={};triangles=[];names=[]
 for e in entities.values():
  render=next((c for c in e['components']if c['type']=='ModelRenderer'and c.get('enabled',True)),None)
  if not render:continue
  ref=paths.get(render['data']['model']['guid']);m=transform(e)
  if not ref or m is None:continue
  path,scale=ref
  if path not in cache:
   vertices=[];faces=[]
   for line in path.read_text(encoding='utf-8',errors='replace').splitlines():
    if line.startswith('v '):vertices.append([float(x)for x in line.split()[1:4]])
    elif line.startswith('f '):
     f=[int(x.split('/')[0])-1 for x in line.split()[1:]]
     for i in range(1,len(f)-1):faces.append([f[0],f[i],f[i+1]])
   cache[path]=(np.asarray(vertices),np.asarray(faces,dtype=int))
  v,f=cache[path]
  if not len(v)or not len(f):continue
  points=np.c_[v*scale,np.ones(len(v))]@m.T;points=points[:,:3]
  lo,hi=points.min(0),points.max(0)
  if hi[0]<31 or lo[0]>40 or hi[2]<-14 or lo[2]>-7 or lo[1]>3.5 or hi[1]<0:continue
  tris=points[f];keep=(tris.max(1)[:,0]>=31)&(tris.min(1)[:,0]<=40)&(tris.max(1)[:,2]>=-14)&(tris.min(1)[:,2]<=-7)
  triangles.append(tris[keep]);names.extend([e['name']]*int(keep.sum()))
 tris=np.concatenate(triangles);origin=tris[:,0];edge1=tris[:,1]-origin;edge2=tris[:,2]-origin
 targets=np.asarray([[36.55,.10,-10.43],[36.55,.10,-9.97],[36.55,.9,-10.2],[36.55,1.75,-10.2],
                     [36.55,.95,-10.48],[36.55,.95,-9.94],[34.86,1.08,-10.32],[34.86,.08,-10.32],[34.86,1.7,-10.32]])
 def clear(eye,target):
  direction=target-eye;length=np.linalg.norm(direction);direction/=length
  h=np.cross(np.broadcast_to(direction,edge2.shape),edge2);det=np.einsum('ij,ij->i',edge1,h)
  valid=np.abs(det)>1e-8;reciprocal=np.zeros_like(det);reciprocal[valid]=1/det[valid]
  s=eye-origin;u=np.einsum('ij,ij->i',s,h)*reciprocal
  q=np.cross(s,edge1);v=q@direction*reciprocal;d=np.einsum('ij,ij->i',edge2,q)*reciprocal
  valid&=(u>=0)&(v>=0)&(u+v<=1)&(d>.035)&(d<length-.10)
  return not np.any(valid)
 candidates=[]
 for x in np.arange(32.5,39.01,.5):
  for z in np.arange(-12.5,-8.49,.5):
   for y in [1.3,1.7,2.1,2.5]:
    eye=np.array([x,y,z]);center=np.array([35.7,.95,-10.2]);distance=np.linalg.norm(eye-center)
    if distance<1.5 or distance>4.6 or min(np.linalg.norm(eye[[0,2]]-t[[0,2]])for t in targets)<1.1:continue
    flags=[clear(eye,target)for target in targets];count=sum(flags)
    if count>=8:candidates.append({'eye':eye.tolist(),'clearTargets':count,'targets':flags,'score':count*10+min(abs(z+10.2),2)-abs(y-1.7)-abs(distance-2.8)*.5})
 candidates.sort(key=lambda c:-c['score']);result={'type':'Offline render-OBJ visibility survey; needs native inspection','triangles':len(tris),'candidates':candidates[:20]}
 (E/'camera-survey.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
 print(json.dumps({'triangles':len(tris),'best':candidates[:5]}))
if __name__=='__main__':main()
