"""Measure actual Editor Play samples. Never infer visual approval from joint tests."""
import sys,re,json,math
from pathlib import Path
import numpy as np
p=Path(sys.argv[1]);log=(p/'stdout.log').read_text('utf8',errors='replace')
def v(s):return np.fromstring(s,sep=',')
def unit(a):return a/np.linalg.norm(a)
frames=[];coils=[]
for line in log.splitlines():
 if '[PalmFrame] ' in line:
  f,t,phase,h,clock,*fields=line.split('[PalmFrame] ')[1].split()
  row=dict(x.split('=',1) for x in fields)
  row.update(frame=int(f),time=float(t),phase=phase,handName=h,clock=float(clock))
  frames.append(row)
 if '[Coil] ' in line:
  t,*points=line.split('[Coil] ')[1].split()
  if '-' in points:continue
  a,b,c,*bones=map(v,points);axis=unit(c-a);z=unit(b-a-axis*((b-a)@axis));y=np.cross(axis,z)
  d=np.array(bones)-(a+z*.075);along=d@axis;x=d@z;h=d@y;r=np.hypot(x,h)
  sel=(along>-.02)&(along<.26)&(r>.045)&(r<.105)
  angle=np.unwrap(np.arctan2(h[sel],x[sel]))
  coils.append(dict(clock=float(t),joints=int(sel.sum()),radians=float(abs(angle[-1]-angle[0])) if len(angle)>1 else 0))
def peak(phase,h=None):
 return max([abs(float(f['roll'])) for f in frames if f['phase']==phase and (not h or f['handName']==h)] or [0])
visible=[f for f in frames if f['visible']=='true' and f['root']!='-']
idle=[f for f in frames if f['phase']=='dormant']
free=[f for f in visible if f['phase'] in ['grow','hunt'] and f['time']>1.25]
report=dict(samples=len(frames),idleHidden=bool(idle) and all(f['visible']=='false'for f in idle),
 phases=sorted(set(f['phase']for f in frames)),hits=re.findall(r'\[Palm\] confirmed (\w+) t=([\d.]+)',log),
 playerWhipRoll=peak('attack','r'),playerCatchRoll=peak('attack','l'),enemyHitRoll=peak('body_recoil'),
 maxPalmOffsetError=max([abs(np.linalg.norm(v(f['hand'])-v(f['root']))-math.hypot(.065,.012)) for f in visible] or [-1]),
 freeMidMinY=min([v(f['mid'])[1] for f in free] or [-1]),bestCoil=max(coils,key=lambda x:x['radians'],default=None),
 resetSeen=any(f['time']>18.1 and float(f['hp'])==100 for f in idle),
 errors=[x[:500] for x in log.splitlines()if '[ERROR]' in x or 'VUID-' in x],captures=len(list(p.rglob('display.png'))))
(p/'measurements.json').write_text(json.dumps(report,indent=2));print(json.dumps(report,indent=2)[:1600])
