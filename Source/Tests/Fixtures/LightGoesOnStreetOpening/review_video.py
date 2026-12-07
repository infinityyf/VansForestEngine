"""Inspect recorded Play onset without assuming a fixed Editor loading duration."""
from pathlib import Path
import subprocess as sp,re,json,sys,statistics
W=Path('D:/WorkSpace/ForestEngine')
ff=next((W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries').glob('*.exe'))
for name in sys.argv[1:]:
 out=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnStreetOpening_20261206'/name
 src=out/'window.mp4'
 def run(*args):
  return sp.run([ff,'-hide_banner','-y',*map(str,args)],capture_output=True,check=True).stderr.decode(errors='replace')
 trace=run('-i',src,'-vf','scale=160:90,signalstats,metadata=print','-t','55','-f','null','-')
 frames=[]
 for block in trace.split('pts_time:')[1:]:
  def value(k):return float(re.search('signalstats.'+k+'=([0-9.]+)',block)[1])
  frames.append((float(block.split()[0]),value('YAVG'),value('YMAX'),value('YDIF')))
 i=next(i for i,f in enumerate(frames) if f[1]<17 and f[2]<27 and i>1 and all(x[1]<17 for x in frames[i:i+6]))
 start=frames[i][0];rows=[(round(t-start,5),l,m,d) for t,l,m,d in frames[i:] if t<start+10]
 fade=[x for x in rows if x[0]<2.3]
 data=dict(date='2026-12-06',type='WGC Play viewport luma and timing, limited-range Y',firstBlackPTS=start,
  precedingEditorFrames=frames[max(0,i-4):i],firstAboveBlack=next(x[0] for x in rows if x[1]>17),
  largestFadeDrop=max(a[1]-b[1] for a,b in zip(fade,fade[1:])),largestGap=max(b[0]-a[0] for a,b in zip(rows,rows[1:])),
  frames=rows)
 (out/'onset.json').write_text(json.dumps(data,indent=2)+'\n','utf8')
 print(name,start,data['firstAboveBlack'],data['largestFadeDrop'],data['largestGap'])
 if name in ('Native07','Native11'):
  run('-ss',start,'-i',src,'-t','12','-an','-c:v','libx264','-crf','17','-pix_fmt','yuv420p','-movflags','+faststart',out/'opening.mp4')
  run('-ss',start+4,'-i',src,'-frames:v','1','-q:v','2',out/'menu.jpg')
  run('-ss',start,'-i',src,'-vf','fps=3,scale=350:-2,tile=4x7','-frames:v','1','-q:v','2',out/'continuity.jpg')
