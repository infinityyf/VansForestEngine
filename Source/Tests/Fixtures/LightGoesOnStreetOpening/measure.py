"""Measure completed CameraCore samples separately from WGC image review."""
from pathlib import Path
import re,math,json,sys
root=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence/Gameplay/LightGoesOnStreetOpening_20261206')
def vec(s):return tuple(map(float,s.split(',')))
for name in sys.argv[1:]:
 out=root/name;log=(out/'editor.log').read_text('utf8',errors='replace')
 rows=[s.split() for s in re.findall(r'\[StreetReview\] lens (.*)',log)]
 samples=re.findall(r'\[StreetReview\] t=(.*)',log)
 menu=[s for s in samples if ' Menu ' in s]
 assert rows and menu
 first=next(i for i,r in enumerate(rows) if r[1]=='Gameplay')
 edge=rows[first-1:first+2]
 def angle(a,b):
  return math.degrees(math.acos(max(-1,min(1,sum(x*y for x,y in zip(a,b))/(math.hypot(*a)*math.hypot(*b))))))
 idle=[[vec(v) for v in row.split()] for row in re.findall(r'\[StreetReview\] idle Menu (.*)',log)]
 span=[max(math.dist(a[k],b[k]) for a in idle for b in idle) for k in range(3)] if idle else []
 data=dict(idleHeadLeftRightSpanMeters=span,date='2026-12-06',type='Native completed view and route measurements',frames=len(rows),
  missingFrames=sum(int(b[2])-int(a[2])-1 for a,b in zip(rows,rows[1:])),
  maxFrameStepMeters=max(math.dist(vec(a[3]),vec(b[3])) for a,b in zip(rows,rows[1:])),
  maxForwardStepDegrees=max(angle(vec(a[4]),vec(b[4])) for a,b in zip(rows,rows[1:])),
  sweepBlockers=sorted(set(r[9] for r in rows)-{'-'}),torsoRayBlockers=sorted(set(r[10] for r in rows)-{'-'}),
  fov=sorted(set(r[6] for r in rows)),edgeMaxFollowPositionError=max(math.dist(vec(r[3]),vec(r[7])) for r in edge),
  edgeForwardDegrees=max(angle(vec(r[4]),(math.cos(math.radians(4)),-math.sin(math.radians(4)),0)) for r in edge),
  edgeUpDegrees=max(angle(vec(r[5]),(math.sin(math.radians(4)),math.cos(math.radians(4)),0)) for r in edge),
  edge=edge,menuFirst=menu[0],menuLast=menu[-1],menuStable=all('state=Dark combat=0.0000 enemy=dormant clock=0.000' in s and 'shots=0' in s for s in menu),
  starts=log.count('[StreetReview] game.start'),accepted=re.findall(r'\[StreetOpening\] accepted (.*)',log),
  states=re.findall(r'\[WarehouseSequence\] state=(.*)',log),ground=re.findall(r'\[StreetReview\] ground (.*)',log),
  errors=[s[:400] for s in log.splitlines() if re.search(r'\[ERROR\]|Faulted Scripts/|VUID-|\[WarehouseSequenceRoute\] FAIL|\[WarehouseSequence\] ERROR',s)])
 (out/'measurements.json').write_text(json.dumps(data,indent=2)+'\n','utf8')
 print(name,data['frames'],data['starts'],data['states'][-3:],data['errors'][:2])
