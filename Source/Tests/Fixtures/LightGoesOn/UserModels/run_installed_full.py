"""正式安装后的完整交互检查；只恢复临时驱动，不恢复旧模型。"""
from pathlib import Path
import sys,json,importlib.util
F=Path(__file__).parent;W=Path('D:/WorkSpace/ForestEngine');E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelIntegration_20261208'
def load(name,path):
 spec=importlib.util.spec_from_file_location(name,path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
def main():
 case='asset_story'
 if '--case'in sys.argv:
  i=sys.argv.index('--case');case=sys.argv[i+1];del sys.argv[i:i+2]
 assert case in ['asset_story','empty','cancel_guard','cancel_press']
 gen=load('full_generator',F/'run_full.py');source=gen.driver();body="D.__fields.scenario={type='string',default='normal'}\nlocal startInstalled=D.on_start\nfunction D:on_start() self.abortPath=self.gatePath..'.abort';self.switchCase="+json.dumps(case)+";startInstalled(self);vans.log('[KimodoAttackNative] START installed full route')end\n"+r'''
local updateInstalled=D.on_update
function D:on_update(dt)
 updateInstalled(self,dt)
 if self.failed then error('Installed full route failed; see WarehouseSequenceRoute diagnostics')end
 if self.done and not self.installedDone then self.installedDone=true;vans.log('[KimodoAttackNative] DONE installed full route')end
end
'''
 (F/'native_driver.lua').write_text(source.replace('return{Driver=D}',body+'\nreturn{Driver=D}'),'utf-8')
 host=load('native_host',F.parent/'EnemyKimodo/run_native.py');host.E=E;host.F=F
 paths=[E/'coordination.json',W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207/coordination.json']
 for path in paths:
  d=json.loads(path.read_text('utf-8-sig'));d.update(state='INSTALLED_FULL_INTERACTION_VALIDATION',productionPromoted=True,nativeLease=dict(released=False),gpuLease=dict(released=False),blenderLease=dict(released=True));path.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
 try:host.main()
 finally:
  reportPath=E/sys.argv[sys.argv.index('--run')+1]/'run.json'
  if reportPath.exists():
   report=json.loads(reportPath.read_text('utf-8'));report.update(date='2026-12-08',type='formal installed assets native full interaction',case=case);reportPath.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n','utf-8')
  for path in paths:
   d=json.loads(path.read_text('utf-8-sig'));d.update(productionPromoted=True,state='INSTALLED_NATIVE_REVIEW',nativeLease=dict(released=True),gpuLease=dict(released=True));path.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
if __name__=='__main__':main()
