"""当前正式脚印和轮迹场景的无驱动双Play/Stop。"""
from pathlib import Path
import importlib.util,json,sys,time
sys.dont_write_bytecode=True
F=Path(__file__).parent;sp=importlib.util.spec_from_file_location('trace_clean_base',F.parent/'StreetDetail/clean_lifecycle.py');b=importlib.util.module_from_spec(sp);sp.loader.exec_module(b);b.E=b.W/'EngineDoc/07_Evidence/Projects/LightGoesOnFootprintWheelVisibility_20261207';old=b.E.parent/'LightGoesOnSidewalkDecals_20261207';save=b.save
def shared(p,j):
 save(p,j)
 if p==b.E/'coordination.json':save(old/'coordination.json',dict(j,currentEvidence=str(b.E),gpuLease={'released':j['nativeLease']['released']}))
b.save=shared
if __name__=='__main__':
 import run_native
 run_native.require_authoring_scope()
 try:b.main()
 finally:shared(b.E/'coordination.json',{'state':'CLEAN_REVIEW_RELEASED','nativeLease':{'released':True}})
