"""裁出原生无损视口；保留每幅来源hash与相机日志，不调整颜色或曝光。"""
from pathlib import Path
from PIL import Image
import argparse,hashlib,json,re
ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);a=ap.parse_args()
E=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence/Projects/LightGoesOnFootprintWheelVisibility_20261207');R=E/a.run
assert R.is_dir()and R.resolve().is_relative_to(E.resolve())
O=R/'Review';O.mkdir(exist_ok=True)
log=(R/'stdout.log').read_text('utf-8',errors='replace');records=[]
for p in sorted(R.glob('*_lossless_window.png')):
 im=Image.open(p);assert im.size==(2560,1440),im.size
 out=O/p.name.replace('_lossless_window','_viewport');im.crop((406,156,1968,1032)).save(out)
 step=p.name.removesuffix('_lossless_window.png')
 lines=[line for line in log.splitlines()if '[StreetDetailNative] DETAIL_CAPTURE_READY' in line and 'step='+step+' ' in line]
 records.append({'source':p.name,'sourceSha256':hashlib.sha256(p.read_bytes()).hexdigest(),'viewport':out.relative_to(R).as_posix(),'viewportSha256':hashlib.sha256(out.read_bytes()).hexdigest(),'captureEvent':lines})
(O/'frames.json').write_text(json.dumps({'runSha256':hashlib.sha256((R/'run.json').read_bytes()).hexdigest(),'cropXYWH':[406,156,1562,876],'colorExposureOrLightingEdits':False,'frames':records},ensure_ascii=False,indent=2)+'\n','utf-8')
print('Native lossless viewport frames:',len(records))
