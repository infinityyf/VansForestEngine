"""Scoped receipts only. A passing result never substitutes for watching the recorded motion."""
from pathlib import Path
import json,re
E=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence/Gameplay/LightGoesOnStreetOpening_20261206')
def read(p):return json.loads(p.read_bytes())
def log(n):return (E/n/'editor.log').read_text('utf8',errors='replace')
result={}
for n in ('Native09','Native10','Native11','Native12'):
 s=log(n);report=read(E/n/'run.json')
 assert report['restored'] and report['editorClosed'] and report['exit']==report['captureExit']==0
 assert not re.search(r'\[ERROR\]|Faulted Scripts/|VUID-|Validation Error|\[WarehouseSequenceRoute\] FAIL|\[WarehouseSequence\] ERROR',s)
 count=2 if n=='Native09' else 1
 assert s.count('Bound Click event for BtnStartGame -> ui.start_game')==count
 assert s.count('[StreetOpening] BootBlack')==s.count('[StreetOpening] Menu')==count
 if n=='Native10':
  assert report['fixture'] is None and '[StreetReview]' not in s
 else:
  assert s.count('[StreetReview] game.start')==s.count('[StreetOpening] accepted')==count
  assert s.count('[StreetOpening] Gameplay')==count
 result[n]=dict(menus=count,starts=s.count('[StreetReview] game.start'),warnings=sorted(set(x.split('[WARN] ',1)[1] for x in s.splitlines() if '[WARN] ' in x)))
for n in ('Native11','Native12'):
 m=read(E/n/'measurements.json')
 assert not any(m[k] for k in ('errors','missingFrames','sweepBlockers','torsoRayBlockers'))
 assert m['menuStable'] and m['edgeMaxFollowPositionError']<.001 and max(m['edgeForwardDegrees'],m['edgeUpDegrees'])<.01
 assert len(m['fov'])==1 and m['idleHeadLeftRightSpanMeters'][0]>.01
 assert len(m['ground'])==4 and all('Mat_Wet_Asphalt' in x for x in m['ground'])
 assert all(row[-2:]==['0.00','0.00'] for row in m['edge'])
 s=log(n);before=s.split('[StreetOpening] Gameplay')[0]
 assert 'actual Combat.Shot' not in before and 'state=EntryWait' not in before
 assert all(k in s for k in ('state=EntryWait','state=Entry epoch','state=Combat'))
 assert 'state=EntryWait' not in s.split('step=5')[0]
 if n=='Native11':
  assert s.count('single_F case=ordinary')==1 and 'CONTROLLED_ROUTE_FINISHED; actual west withdrawal' in s
  assert float(re.search(r'state=HintWait epoch=1 combat=([\d.]+)',s)[1])>=30
  assert 'state=Complete' in s
 else:
  times=[float(x) for x in re.findall(r'\[StreetReview\] t=([\d.]+) Menu',s)]
  assert max(times)-min(times)>94
  assert 'state=CheckpointReturn epoch=2' in s and 'cct=24.150000,0.921500,-10.450000' in s.split('warehouse X')[-1]
  result[n]['lamp']=re.findall(r'original lamp=(\w+)',s)
  assert result[n]['lamp']==['false','true','false']
  result[n]['menuSampleSpan']=max(times)-min(times)
  result[n]['lateralContact']=[x for x in s.splitlines() if 'Gameplay cct=4.650000' in x and ',2.759' in x]
  assert len(result[n]['lateralContact'])>=2
for n in ('Native10','Native11'):
 o=read(E/n/'onset.json');assert o['firstAboveBlack']>.3 and o['largestFadeDrop']<1
(E/'checks.json').write_text(json.dumps(dict(date='2026-12-06',scope='Native input boundaries, lifecycle, camera and route only',runs=result),indent=2)+'\n','utf8')
print('Scoped checks passed')
