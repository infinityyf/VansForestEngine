from geometry309 import *
import pickle
import argparse
ap=argparse.ArgumentParser();ap.add_argument('--project',type=Path,required=True);ap.add_argument('--work',type=Path,required=True);args=ap.parse_args();project=args.project.resolve();ROOT=args.work.resolve()
s,meshes,physics,hashes=pickle.loads((ROOT/'geometry.cache').read_bytes())
exact=[dict(m,half=m['tri'])for m in meshes]
def unit(v):return v/np.linalg.norm(v)
def camera(p,yaw,pitch):
 y,q=np.radians([yaw,pitch]);right=np.array([np.cos(y),0,-np.sin(y)]);f=-np.array([np.cos(q)*np.sin(y),np.sin(q),np.cos(q)*np.cos(y)]);c=np.array(p)+[0,1.5,0]-2.4*f+.93*right;return c,f,c+100*f
# 只用已接受原生静态pose的镜头附近偏移做选点估计，不伪装成新角度骨骼求值。
def plan(p,target):
 p=np.array(p,float);target=np.array(target,float);f=unit(target-(p+[0,1.39,0]))
 for _ in range(30):
  h=unit(f*np.array([1,0,1]));right=np.array([-h[2],0,h[0]]);lens=p+.44*h+.15*right+[0,1.39,0];d=unit(target-lens);b=p+[0,1.5,0]+.93*right-lens
  t=np.dot(b,d)+np.sqrt(np.dot(b,d)**2+97.6**2-np.dot(b,b));f=unit((t*d-b)/97.6)
 yaw=math.degrees(math.atan2(-f[0],-f[2]));pitch=-math.degrees(math.asin(f[1]));c,f,t=camera(p,yaw,pitch)
 return dict(player=p.tolist(),controlYaw=yaw,controlPitch=pitch,predictedC=c.tolist(),predictedF=f.tolist(),predictedT=t.tolist(),lensEstimate=lens.tolist(),axisToActualTarget=unit(target-lens).tolist(),target=target.tolist(),rangeMeters=float(np.linalg.norm(target-lens)),cameraToTargetParallaxDegrees=math.degrees(math.acos(np.clip(np.dot(unit(target-c),f),-1,1))))
rows=[]
for name,p,eye,intended,tags in [('outside',[3.1,.055,1.25],[5.25,1.6,1.7],[3.02,1,-1.69],['Jacket']),('receipt',[4.8,.04,-4],[4.7,.58,-2],[4.679,.30,-1.366],['Evidence_Receipt'])]:
 surface=focus_ray(eye,intended,tags,exact);q=plan(p,surface['target']);q.update(id=name,observer=eye,observerTarget=surface['target'],observerSurface=surface)
 hit=ray(q['lensEstimate'],np.array(q['target'])+(np.array(q['target'])-q['lensEstimate'])*.001,meshes,False);q['lensEstimateFirstOpaque']=hit[0]if hit else None
 glass=[]
 for m in meshes:
  if m['transparent']:
   fake=dict(m,transparent=False);h=ray(q['lensEstimate'],q['target'],[fake],False)
   if h:glass+=h
 q['lensEstimateGlassCrossings']=glass
 q['observerNearOpaque']=nearest(eye,meshes);rows.append(q)
report=dict(date='2026-12-04',status='CPU_CANDIDATE_NATIVE_NOT_RUN',sceneSHA256=sha(project/'Scenes/LightGoesOn.json'),routes=rows,sourceHashes=hashes,renderCount=len(meshes),physicsCount=len(physics),physicsTriangles=sum(len(p['tri'])for p in physics),lampEstimateWarning='Measured reference near-horizontal pose offsets only. SourceAim/retarget at new pitch can move lens; no offline full-pose evaluation. Native probe must validate actual Lens/Axis/target footprint and adjust CameraFollow fields only if necessary.')
(ROOT/'geometry_plan.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
with (ROOT/'candidates.txt').open('w',encoding='utf-8')as f:
 for q in rows:f.write(q['id']+' '+' '.join(map(str,q['player']+[q['controlYaw'],q['controlPitch']]))+'\n')
for q in rows:print(json.dumps({k:v for k,v in q.items()if k not in ['observerSurface']},ensure_ascii=False))
