"""Compare recorded final component transforms against a target clip, without driving pose."""
import sys,json,math
from pathlib import Path
sys.dont_write_bytecode=True
project,run=map(lambda s:Path(s).resolve(),sys.argv[1:3])
sys.path.insert(0,str(project/'SourceAssets/WarehouseInteraction_20261205'))
from author_holster_candidate import init,fk,R,mat,quat,rot,X,Y,np
side=sys.argv[3];clip=Path(sys.argv[4])
raw=clip.read_bytes()
def v(a):return np.array([a[k]for k in 'xyz'])
def q(a):return mat(np.array([a[k]for k in 'xyzw']))
angle=lambda m:float(np.degrees(np.arccos(np.clip((np.trace(m)-1)/2,-1,1))))
rows=[]
for line in (run/'events.jsonl').read_text().splitlines():
 e=json.loads(line)
 if e['kind']!='final_pose'or e['side']!=side:continue
 t=e['t'];_,parents,_,l=init(raw,t);w=fk(l,parents);j=e['joints']
 W=rot(Y,e['rotation']['y'])@rot(X,-90)
 out=dict(t=t,reach=e.get('reach'),layer=e.get('layer'),torch=e.get('torch'))
 for n in ['upperarm','lowerarm','hand','index_01','middle_01','pinky_01']:
  b=n+'_'+side;a=j[n]['component'];Q=q(a['rotation']);P=v(a['position'])
  out[n]=dict(componentCm=float(np.linalg.norm(P-w[b][:3,3])),worldCheckMm=float(1000*np.linalg.norm(v(e['root'])+W@P/100-v(j[n]['world']))),rotationDeg=angle(Q@R(w[b]).T))
  parent=parents[b].rsplit('_',1)[0]
  if parent in j:
   rel=q(j[parent]['component']['rotation']).T@Q@R(l[b]).T
   axis=l[b][:3,3].copy();axis/=np.linalg.norm(axis);z=quat(rel)
   out[n].update(localDeg=angle(rel),twistDeltaDeg=math.degrees(2*math.atan2(z[:3]@axis,z[3])))
 rows.append(out)
assert rows
(run/'pose_comparison.json').write_text(json.dumps(rows,separators=(',',':')))
for t in [0,.58,1.2,1.55,1.8,2.2,2.45,2.7,2.97,3.19,3.47,3.8,4.4]:
 r=min(rows,key=lambda a:abs(a['t']-t));print(round(r['t'],3),r['reach'],*[tuple(round(r[n].get(k,float('nan')),2)for k in ('componentCm','rotationDeg','twistDeltaDeg'))for n in ['upperarm','lowerarm','hand','index_01']])
print('world check mm',max(r[n]['worldCheckMm']for r in rows for n in ('upperarm','hand')))

