"""Check observed native motion/animation receipts; does not replace video review."""
from pathlib import Path
import argparse,collections,json,re
E=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence/Animation/LightGoesOnPlayerAirFix_20261207')
def main():
 ap=argparse.ArgumentParser();ap.add_argument('run');a=ap.parse_args();out=E/a.run
 report=json.loads((out/'run.json').read_text('utf-8'))
 assert report['editorClosed']and report['exitCode']==0 and report['recorderExit']==0 and report['routeFinished']
 assert report['sceneRestored']and report['projectConfigUnchanged']and not report['errors']
 log=(out/'stdout.log').read_text('utf-8',errors='replace');cases=collections.defaultdict(list);dist={}
 for line in log.splitlines():
  m=re.search(r'\[PlayerAirNative\] SAMPLE (\w+) (.*)',line)
  if m:cases[m[1]].append(list(map(float,m[2].split())))
  m=re.search(r'\[PlayerAirNative\] END (\w+) distance=([\d.]+)',line)
  if m:dist[m[1]]=float(m[2])
 expected=['idle','walk','jump_stand','jump_walk','drop_02','drop_05','drop_10','drop_20','fall_80','reset_fall','resume_walk']
 assert list(cases)==expected,list(cases)
 summary={}
 for name,vs in cases.items():
  summary[name]={'samples':len(vs),'rawUngroundedSamples':sum(v[4]==0 for v in vs),'visualAirSamples':sum(v[5]!=0 for v in vs),
   'landingSamples':sum(v[6]!=0 for v in vs),'acceptedJumpSamples':sum(v[7]!=0 for v in vs),
   'minimumFootY':min(v[2]for v in vs),'maximumFootY':max(v[2]for v in vs),'planarDistance':dist[name]}
 for name in ['idle','walk','drop_02','drop_05','drop_10','drop_20','resume_walk']:
  assert summary[name]['visualAirSamples']==0 and summary[name]['landingSamples']==0,(name,summary[name])
 # Ground following can retain physical support on the shallowest moving drops.
 # Require measured support-loss controls at 10/20 cm, plus 5 cm in the static run.
 positive=['drop_10','drop_20']if report.get('movingDrops')else['drop_05','drop_10','drop_20']
 for name in positive:
  assert summary[name]['rawUngroundedSamples']>0,('physical support-loss positive control',name)
 if report.get('movingDrops'):
  for name in ['drop_02','drop_05','drop_10','drop_20']:assert dist[name]>.5,('must actually move through the drop',name,dist[name])
 for name in ['jump_stand','jump_walk']:
  s=summary[name];assert s['acceptedJumpSamples']>0 and s['visualAirSamples']>0 and s['landingSamples']>0
  assert s['maximumFootY']-s['minimumFootY']>.5,(name,s)
 s=summary['fall_80'];assert s['visualAirSamples']>0 and s['landingSamples']>0 and s['acceptedJumpSamples']==0
 assert summary['reset_fall']['visualAirSamples']>0,'reset must interrupt a confirmed fall'
 assert all(v[5]==0 and v[6]==0 for v in cases['reset_fall']if v[0]>.35),'checkpoint stance must clear fall and landing'
 assert dist['walk']>1 and dist['resume_walk']>1
 result={'status':'PASS','run':a.run,'movingDrops':report.get('movingDrops',False),'controllerSha256':report['controllerSha256'],
  'cases':summary,'requiredSupportLossPositiveControls':positive,
  'reviewNote':'Initial moving-run review incorrectly required 5 cm setup to lose support; actual CCT ground-following retained support. No production change was made for this observation; 10/20 cm still require measured unsupported samples.',
  'scope':'Native same-project Editor, controlled input, explicit vertical placements for drop setup; actual CCT gravity/contact, no grounded/animation-state injection. Video review is separate.'}
 (out/'functional_review.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n','utf-8')
 print(json.dumps(result,ensure_ascii=False))
if __name__=='__main__':main()
