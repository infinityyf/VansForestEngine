-- 仅隔离原生夹具；用实际 Transform 穿门并采样最终骨骼，不进入正式行为。
local M={Driver={}}
function M.Driver:on_start()
 self.time=0;self.report=0
 self.actor=assert(vans.find_object('DemoEntryActor'))
 self.animation=assert(vans.find_object_by_guid('eaee199a-55f9-52f7-9b58-d36da034a752')):get_anim_comp()
 self.minNeck=math.huge;self.maxNeck=-math.huge
 self.minFoot=math.huge;self.maxFoot=-math.huge
end
function M.Driver:on_update(dt)
 self.time=self.time+dt;self.report=self.report+dt
 local x=-1.5+math.max(0,math.min(1,(self.time-1)*.65))
 self.actor:get_transform():set_position(x,.025,0)
 local neck=self.animation:get_bone_world_position('neck_01')
 local foot=self.animation:get_bone_world_position('foot_l')
 if self.time>3 then
  self.minNeck=math.min(self.minNeck,neck.y);self.maxNeck=math.max(self.maxNeck,neck.y)
  self.minFoot=math.min(self.minFoot,foot.z);self.maxFoot=math.max(self.maxFoot,foot.z)
 end
 if self.report>=1 and self.time>3 then
  self.report=0
  vans.log(string.format('[OfficeTieDemoNative] t=%.2f neckRange=%.5f footRange=%.5f',self.time,self.maxNeck-self.minNeck,self.maxFoot-self.minFoot))
 end
end
return M
