"""Compare real GPU captures of authored point-light mutations.
These numeric checks do not replace concept matching or manual Editor acceptance.
"""
import argparse,json,hashlib
from pathlib import Path
import numpy as np
from PIL import Image
p=argparse.ArgumentParser();p.add_argument('directory',type=Path);args=p.parse_args();root=args.directory
native=json.loads((root/'native_result.json').read_text('utf-8'));assert native['status']=='CAPTURED',native
def image(name):return np.asarray(Image.open(root/(name+'.ppm')),dtype=np.float64)/255
def region(a):h,w=a.shape[:2];return a[int(h*.27):int(h*.60),int(w*.36):int(w*.65)]
def mean(name):return float(region(image(name)).mean())
def delta(a,b):return float(np.abs(region(image(a))-region(image(b))).mean())
results=[]
def check(name,value,passed):results.append(dict(check=name,measurement=value,passed=bool(passed)))
check('on_off_visible_influence',mean('on')-mean('off'),mean('on')-mean('off')>.01)
for a,b,label in [('on','moved','position'),('moved','radius','radius'),('restored','occluder','dynamic_shadow_occluder')]:
 value=delta(a,b);check(label,value,value>.002)
red=region(image('red')).mean(axis=(0,1));check('color_red_channel',red.tolist(),red[0]>max(red[1],red[2])*1.2+.005)
check('occluder_return',delta('restored','occluder_restore'),delta('restored','occluder_restore')<.035)
value=mean('behind_camera')-mean('behind_off');check('offscreen_source_still_lights_visible_G2',value,value>.005)
black,relight=image('blackout'),image('relight');value=float(relight.mean()-black.mean());check('warehouse_all_lamps_relight',value,value>.005)
value=float(np.abs(image('afternoon')-image('dusk')).mean());check('day_dusk_physical_profiles_differ',value,value>.01)
if (root/'wall_spot_baseline.ppm').exists():
 def floor(name):
  a=image(name);h,w=a.shape[:2];return a[int(h*.60):int(h*.88),int(w*.35):int(w*.75)]
 value=float(np.abs(floor('wall_spot_baseline')-floor('wall_spot_occluder')).mean())
 check('wall_fixture_dynamic_floor_shadow',value,value>.008)
 value=float(np.abs(floor('wall_spot_baseline')-floor('wall_spot_restore')).mean())
 check('wall_fixture_occluder_return',value,value<.04)
for path in root.glob('*.ppm'):Image.open(path).save(path.with_suffix('.png'))
snapshot=root/'source_scene.json'
report=dict(status='PASS'if all(x['passed']for x in results)else'FAIL',date='2026-12-03',checks=results,
 sourceSceneSHA256=hashlib.sha256(snapshot.read_bytes()).hexdigest()if snapshot.exists()else None,
 scope='GPU displayed pixel differences in a fixed G2 ROI; existing Script/Transform light path, dynamic shadow blocker, behind-camera influence; not visual art acceptance or all engine culling cases')
(root/'lighting_pixel_checks.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8');print(json.dumps(report));raise SystemExit(0 if report['status']=='PASS'else 1)
