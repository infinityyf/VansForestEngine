-- 隔离原生场景的输入驱动，不进入正式项目行为。
local M={};M.Motion={}
local function smooth(x)x=math.max(0,math.min(1,x));return x*x*(3-2*x)end
local function blend(a,b,w)
 local d=a[1]*b[1]+a[2]*b[2]+a[3]*b[3]+a[4]*b[4];local s=d<0 and -1 or 1
 local q={};local n=0;for i=1,4 do q[i]=a[i]*(1-w)+b[i]*w*s;n=n+q[i]*q[i]end
 n=math.sqrt(n);for i=1,4 do q[i]=q[i]/n end;return q
end
function M.Motion:on_start()
 self.time=0;self.transform=self:get_object():get_transform();self.anim=self:get_object():get_anim_comp()
 self.poses=require('tie_motion_pose');self.phase=nil
end
function M.Motion:on_update(dt)
 self.time=self.time+dt;local t=self.time
 local x=t<1 and 0 or .32*math.sin((t-1)*2.3)
 local yaw=t<4 and 0 or 45*math.sin((t-4)*1.7)
 if t>10 and t<10.1 then x=x+1.0 end
 if t>6 and t<8 then x=0;yaw=0 end
 if t>11.5 then x=0;yaw=0 end
 self.transform:set_position(x,.025,0)
 self.transform:set_rotation(0,yaw,0)
 local w=smooth((t-4)/2)*(1-smooth((t-8)/2))
 for i,p in ipairs(self.poses)do
  local q=blend(p.rest,p.target,w);self.anim:set_quaternion('ContactArm'..i,q[1],q[2],q[3],q[4])
 end
 local phase=t<1 and'idle'or t<4 and'translation'or t<8 and'arm-contact'or t<10 and'arm-return'or t<11.5 and'teleport'or'stopped'
 if phase~=self.phase then self.phase=phase;vans.log('[OfficeTieValidation] phase='..phase)end
end
return M
