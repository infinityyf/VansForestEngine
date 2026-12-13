"""Preserve scoped native assertions without presenting them as art acceptance."""
from pathlib import Path
import re,json
E=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207')
def extract(run):
 p=E/run;report=json.loads((p/'run.json').read_text());log=(p/'stdout.log').read_text('utf-8',errors='replace')
 events=[line for line in log.splitlines()if'[StreetDetailNative]'in line and any('] '+key+' 'in line for key in ('SUPPORT','SUPPORT_PASS','SUPPORT_PROBE','PAVING_SUPPORT','FACILITY_ROOF','FACILITY_ACCESS','FACILITY_DOOR','FACILITY_FRONT','FACILITY_BORROW_PASS','JUMP_REQUEST','SECOND_JUMP_REQUEST','BOUNDARY_PASS','INTERNAL_TRAVERSAL_PASS','CHAIN_FIRST_JUMP','CHAIN_TOP_GROUNDED','CHAIN_SECOND_JUMP','DONE'))]
 checks={'run':run,'sceneSha256':report['formalSceneSha256'],'routeCase':report['routeCase'],'routeFinished':report.get('routeFinished',False),'explicitActorPlacement':report['explicitActorPlacement'],'errors':report['errors'],'exitCode':report['exitCode'],'sceneRestored':report['sceneRestored'],'events':events,'scope':'Engine input/CCT/physics only; not a replacement for native continuous image review; no warehouse gameplay.'}
 (p/'checks.json').write_text(json.dumps(checks,ensure_ascii=False,indent=2)+'\n','utf-8');return{**{k:v for k,v in checks.items()if k!='events'},'eventCount':len(events)}
if __name__=='__main__':
 import argparse
 ap=argparse.ArgumentParser();ap.add_argument('runs',nargs='+');a=ap.parse_args()
 for run in a.runs:print(json.dumps(extract(run),ensure_ascii=False))
