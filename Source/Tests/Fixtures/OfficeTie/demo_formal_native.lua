-- 完整场景副本的演示验收；真实主角 CCT 过门。正式项目不附加此驱动。
local M={Driver={}}
local observer=require('warehouse_observer')
function M.Driver:on_start()
 self.time=0;self.report=0;self.ready=false
 self.minFoot=math.huge;self.maxFoot=-math.huge
 self.minTip=math.huge;self.maxTip=-math.huge
end
function M.Driver:on_update(dt)
 self.time=self.time+dt;self.report=self.report+dt
 local actor=observer.actor()
 if not self.ready and self.time>.7 and actor then
  require('street_opening').reset();require('demohall_runtime').begin_game();require('ui_flow').hide_start()
  assert(require('connecting_workshop_door').activate())
  local lights=require('slice_lighting')
  lights.workshopOwner.workshopPhase='OfficeReady';lights.workshopOwner.workshopTime=2
  self.cct=actor.object:get_cct_comp()
  local foot=actor.object:get_transform():get_position();local center=self.cct:get_position()
  self.cct:set_position({x=8.05,y=.025+center.y-foot.y,z=-5.5})
  self.ready=true;self.startTime=self.time
  self.animation=vans.find_object_by_guid('eaee199a-55f9-52f7-9b58-d36da034a752'):get_anim_comp()
  self.tie=vans.find_object_by_guid('2890df8a-350a-50ed-937f-5c84054df9a6'):get_anim_comp()
  vans.log('[OfficeTieDemoFormal] primed actual player and existing push hinge')
 end
 if not self.ready then return end
 local p=actor.object:get_transform():get_position()
 local move=self.time-self.startTime>.5 and p.x<9.05
 -- moveInput 为视角局部方向；90°视角的前方(+Z)才是世界 +X。
 self.cct:set_motion_intent({x=0,y=0,z=1},move and .7 or 0,90,90,false,5.5,16)
 if p.x>8.8 then
  local foot=self.animation:get_bone_component_position('foot_l')
  local tip=self.tie:get_bone_component_position('tie_tip')
  self.minFoot=math.min(self.minFoot,foot.z);self.maxFoot=math.max(self.maxFoot,foot.z)
  self.minTip=math.min(self.minTip,tip.z);self.maxTip=math.max(self.maxTip,tip.z)
 end
 if self.report>1 then
  self.report=0
  vans.log(string.format('[OfficeTieDemoFormal] t=%.2f actualFoot=(%.4f,%.4f,%.4f) footRange=%.5f tipRange=%.5f',
   self.time,p.x,p.y,p.z,self.maxFoot-self.minFoot,self.maxTip-self.minTip))
 end
end
return M
