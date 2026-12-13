"""当前正式项目无注入驱动的两轮Play/Stop。"""
from pathlib import Path
import importlib.util,json,time,sys
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location('sidewalk_clean_base',F.parent/'StreetDetail/clean_lifecycle.py');base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.E=base.W/'EngineDoc/07_Evidence/Projects/LightGoesOnSidewalkDecals_20261207'
if __name__=='__main__':
 curb=base.E.parent/'LightGoesOnStreetCurb_20261207/coordination.json';deadline=time.monotonic()+360
 while not json.loads(curb.read_text('utf-8-sig'))['nativeLease']['released']:
  assert time.monotonic()<deadline;time.sleep(.2)
 base.save(base.E/'coordination.json',{'state':'CLAIMED_FOR_CLEAN_LIFECYCLE','nativeLease':{'released':False}})
 try:
  pub=json.loads((base.E/'publication.json').read_text('utf-8-sig'));assert base.sha(base.P/'Scenes/LightGoesOn.json')==pub['sceneSha256']
  base.main()
 finally:
  base.save(base.E/'coordination.json',{'state':'CLEAN_LIFECYCLE_RELEASED','nativeLease':{'released':True}})
