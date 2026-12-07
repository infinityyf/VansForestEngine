"""Verify native light-driven GI on matching warehouse receiving surfaces.

This reports energy response and current-probe publication, not all-room leak,
art-direction, FPS, or continuous response-time acceptance.
"""
from pathlib import Path
import argparse,json,hashlib
import numpy as np
from PIL import Image

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('directory',type=Path)
args=parser.parse_args();root=args.directory
read=lambda p:json.loads(p.read_text('utf-8-sig'))
native=read(root/'profile-validation.json')
events=read(root/'data/gi_event_report.json')
assert native['passed'] and events['executionPassed'] and events['runtimeRestored']
captures=sorted((root/'data').glob('gi-event-*'),key=lambda p:int(p.name.rsplit('-',1)[1]))
assert len(captures)==3
arrays=[]
for path in captures:
 metadata=read(path/'gi_views/capture.json');images={}
 for name in ['position','normal','raw','filtered']:
  s=metadata['images'][name]
  a=np.fromfile(path/f'gi_views/{name}.bin',dtype=s['dtype']).reshape(s['layers'],s['height'],s['width'],s['components'])[0].astype(np.float32)
  assert np.isfinite(a).all(),f'Nonfinite {path.name}/{name}'
  images[name]=a
 arrays.append(images)
p=arrays[0]['position'];n=arrays[0]['normal'][...,:3]
matching=(p[...,3]>0)&(np.linalg.norm(n,axis=-1)>.1)
for image in arrays[1:]:
 matching&=(np.linalg.norm(p[...,:3]-image['position'][...,:3],axis=-1)<.03)
 matching&=np.sum(n*image['normal'][...,:3],axis=-1)>.95
deep=matching&(p[...,0]>34)&(p[...,0]<40.1)&(p[...,1]>.1)&(p[...,1]<3.2)&(p[...,2]>-13.5)&(p[...,2]<-8.6)
assert deep.sum()>1000,'No meaningful deep warehouse receiving area'
weights=np.array([.2126,.7152,.0722],dtype=np.float32)
rows=[]
for path,image in zip(captures,arrays):
 row=dict(capture=path.name,receivingPixels=int(deep.sum()))
 for name in ['raw','filtered']:
  luminance=image[name][...,:3]@weights
  row[name]=dict(mean=float(luminance[deep].mean()),median=float(np.median(luminance[deep])),
                 p95=float(np.percentile(luminance[deep],95)),zeroFraction=float(np.mean(luminance[deep]<1e-5)))
 rows.append(row)
on,off,restored=[r['filtered']['mean']for r in rows]
gi=events['metadata']['gi'];regions=gi['regions']
checks=dict(nonzeroIndirectOn=on>1e-4,indirectDropsWithSourcesOff=off<on*.6,
 restoredWithinConvergenceBand=.6<restored/on<1.4,
 allRequestedPublished=all(r['requestedProbes']==r['publishedEligible']for r in regions),
 noMissingResidency=all(r['missingResidency']==0 for r in regions),
 validSupport=all(r['supportEnvelopeViolations']==0 and r['unrequestedPublications']==0 for r in regions),
 actualFineSpacing=gi['fixedWorld']['minProbeSpacing']==.25 and gi['fixedWorld']['levelCount']==5,
 actualBudgets=gi['maxWorldRaysPerFrame']==65536 and gi['maxProbeUpdatesPerFrame']==192)
report=dict(date='2026-12-03',type='NativeGIResponseVerification',status='PASS'if all(checks.values())else'FAIL',
 scope=__doc__,checks=checks,captures=rows,offToOnRatio=off/on,restoredToOnRatio=restored/on,
 activeAllocationBytes=gi['activeAllocationBytes'],actualFixedWorld=gi['fixedWorld'],regions=regions,
 limitations=['Editor Preview fixed warehouse view only; Play and window-view acceptance are separate.',
 'Published point/spot sources are edited here; emissive diffuser meshes remain on intentionally. Game blackout switches both.',
 'No all-room/door/roof light-leak guarantee, no continuous wall-clock convergence claim; captures drain GPU work.',
 'Geometry participation attachment lists multi-mesh children only; ordinary static TLAS membership comes from native build log.'])
(root/'gi_response_checks.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
sheet=Image.new('RGB',(1280,240))
for i,path in enumerate(captures):sheet.paste(Image.open(path/'display.png').resize((426,240)),(426*i,0))
sheet.save(root/'gi_on_off_restored.png')
print(json.dumps(report,ensure_ascii=False,indent=2));raise SystemExit(0 if report['status']=='PASS'else 1)
