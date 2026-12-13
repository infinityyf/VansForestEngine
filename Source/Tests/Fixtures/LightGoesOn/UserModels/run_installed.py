"""验证已正式安装的资源，只临时添加驱动，绝不回滚模型到旧版本。"""
from pathlib import Path
import importlib.util,json,sys
F=Path(__file__).parent;W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelIntegration_20261208'
def load_module(name,path):
 spec=importlib.util.spec_from_file_location(name,path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
def main():
 generator=load_module('driver_generator',F/'run_native.py');generator.make_driver()
 g=generator.Glb(P/'Assets/Crowd/CitySample/TownJacketLOD0.glb');v,n,u,j,w,f=g.geometry(0);names=[g.names[int(i)]for i in generator.np.unique(j[w>1e-7])]
 source=(F/'native_driver.lua').read_text('utf-8');body='local garmentBones={'+','.join(json.dumps(n)for n in names)+'}\n'+r'''
local beforeGarmentUpdate=D.on_update
function D:on_update(dt)
 beforeGarmentUpdate(self,dt)
 self.garmentClock=(self.garmentClock or 0)+dt
 if self.garmentClock<.125 or not exists(self.gatePath)then return end
 self.garmentClock=0;local a=self.enemy:get_anim_comp();local rows={}
 for _,name in ipairs(garmentBones)do
  local b=a:get_bone_component_transform(name)
  if b then local p,q=b.position,b.rotation;rows[#rows+1]=string.format('%s:%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g',name,p.x,p.y,p.z,q.x,q.y,q.z,q.w)end
 end
 vans.log('[GarmentFinalPose] phase='..tostring(S.phase)..' clip='..tostring(S.enemyController and S.enemyController.enemyClip)..' loco='..tostring(S.locomotion and S.locomotion.state)..' nodes='..table.concat(rows,';'))
end
'''
 source=source.replace('return{Driver=D}',body+'\nreturn{Driver=D}');(F/'native_driver.lua').write_text(source,'utf-8')
 host=load_module('native_host',F.parent/'EnemyKimodo/run_native.py');host.E=E;host.F=F
 for root in [E,W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207']:
  path=root/'coordination.json';d=json.loads(path.read_text('utf-8-sig'));d.update(productionPromoted=True,state='INSTALLED_NATIVE_VALIDATION',nativeLease=dict(released=False,owner='01a24fd8-625b-7790-8a8b-40ada688ea87'),gpuLease=dict(released=False));path.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
 try:host.main()
 finally:
  for root in [E,W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207']:
   path=root/'coordination.json';d=json.loads(path.read_text('utf-8-sig'));d.update(productionPromoted=True,state='INSTALLED_REFINEMENT_REVIEW',nativeLease=dict(released=True),gpuLease=dict(released=True));path.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf-8')
if __name__=='__main__':main()
