"""本专项独立证据与最新场景门控；复用原生输入/WGC，不发送系统鼠键。"""
from pathlib import Path
import importlib.util,sys,json,os
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location('sidewalk_native_base',F.parent/'StreetDetail/run_native.py')
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.F=F;base.E=base.W/'EngineDoc/07_Evidence/Projects/LightGoesOnSidewalkDecals_20261207'
original_popen=base.subprocess.Popen
def launch(command,*args,**kw):
 command=list(command)
 if str(command[0])==str(base.EXE):kw['env']=dict(kw['env'],FORESTENGINE_AUTOPLAY_SECONDS='245')
 elif str(command[0])==str(base.FF) and '-t' in command:command[command.index('-t')+1]='255'
 return original_popen(command,*args,**kw)
base.subprocess.Popen=launch
def files():
 roots=['Assets/Slice/SidewalkDecals20261207','Assets/Slice/StreetAccumulation20261207/UniquePavingStains']
 result={p.relative_to(base.P).as_posix():base.sha(p) for r in roots for p in sorted((base.P/r).rglob('*')) if p.is_file()}
 for r in ['Scripts/leon_survival_controller.lua','Assets/HandCombat/Enemy/PalmWhip.vclip','Assets/HandCombat/Enemy/PalmCatch.vclip']:result[r]=base.sha(base.P/r)
 return result
base.own_runtime_files=files
if __name__=='__main__':
 curb=base.E.parent/'LightGoesOnStreetCurb_20261207/coordination.json'
 if curb.exists():assert json.loads(curb.read_text('utf-8-sig'))['nativeLease']['released'],'Concurrent curb owner holds native slot'
 pub=json.loads((base.E/'publication.json').read_text('utf-8-sig'))
 assert base.sha(base.P/'Scenes/LightGoesOn.json')==pub['sceneSha256'],'Current publication only'
 lease=json.loads((base.W/'EngineDoc/07_Evidence/Animation/LightGoesOnEnemyKimodoAttacks_20261207/coordination.json').read_text('utf-8-sig'))
 assert lease['nativeLease']['released'] and lease['gpuLease']['released']
 base.main()
