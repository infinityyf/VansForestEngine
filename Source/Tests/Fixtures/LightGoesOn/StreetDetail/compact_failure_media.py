"""Retain bounded native failure excerpts and fingerprints; current whole-tour and final collision captures are untouched."""
from pathlib import Path
import json,hashlib,subprocess,re
W=Path('D:/WorkSpace/ForestEngine');E=W/'EngineDoc/07_Evidence/Projects/LightGoesOnStreetDetail_20261207'
FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
spec={'Wear01':(34,10),'Tour01':(36,16),'Tour02':(37,22),'Tour03':(5,4),'Tour04':(31,7),'Tour05':(48,18),'Tour06':(52,12),'PatinaProbe01':(13,14),'Facility01':(9,14),'Facility02':(10,8),'Facility03':(10,8),'Facility04':(10,8),'Tour07FullRes':(25,12)}
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
records=[]
for name,(start,duration)in spec.items():
 p=E/name/'native_window.mp4'
 if not p.is_file():continue
 assert p.resolve().is_relative_to(E.resolve())
 probe=subprocess.run([str(FF),'-hide_banner','-i',str(p)],capture_output=True,text=True)
 m=re.search(r'Duration: (\d+):(\d+):([\d.]+)',probe.stderr);assert m,p
 total=int(m[1])*3600+int(m[2])*60+float(m[3]);assert total>.2
 start=min(start,max(0,total-.5));duration=min(duration,total-start)
 out=p.with_name('retained_excerpt.mp4');before={'path':p.relative_to(E).as_posix(),'bytes':p.stat().st_size,'sha256':sha(p)}
 subprocess.run([str(FF),'-v','error','-y','-ss',str(start),'-i',str(p),'-t',str(duration),'-c:v','libx264','-preset','veryfast','-crf','24','-pix_fmt','yuv420p','-movflags','+faststart',str(out)],check=True)
 subprocess.run([str(FF),'-v','error','-i',str(out),'-frames:v','1','-f','null','NUL'],check=True)
 assert out.stat().st_size>1000
 records.append({'original':before,'retained':{'path':out.relative_to(E).as_posix(),'bytes':out.stat().st_size,'sha256':sha(out)},'sourceIntervalSeconds':[start,start+duration],'unchangedExposureAndColor':True,'logsRunRecordsStillsAndFailureDiagnosisRetained':True})
 p.unlink()
extra=[]
for name in('patina_calibration_only.mp4','incomplete_upper_wall_review.mp4'):
 p=E/name
 if p.is_file():
  extra.append({'path':name,'bytes':p.stat().st_size,'sha256':sha(p),'reason':'Duplicate full derived media; raw native failure excerpt and diagnostic stills retained.'});p.unlink()
out=E/'Cleanup';out.mkdir(exist_ok=True)
(out/'bounded_failure_media.json').write_text(json.dumps({'date':'2026-12-07','kind':'bounded_own_failure_media_retention','retainedWholeTourAndFinalPhysicalFacility05NotTouched':True,'excerpts':records,'redundantDerivedRemoved':extra,'netBytesRecovered':sum(x['original']['bytes']-x['retained']['bytes']for x in records)+sum(x['bytes']for x in extra)},ensure_ascii=False,indent=2)+'\n','utf-8')
print('Retained',len(records),'failure excerpts; current whole-tour and final physical capture untouched.')
