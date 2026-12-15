-- 生产 Lua 组件的时间、传送、启停及实例隔离合同；物理命中由原生测试另验。
local core=require('constrained_tie_core')
local config=require('office_male_tie_config')
local reference=require('tie_contract_bodies')
local C=require('constrained_tie').ConstrainedTie
local bodyObjects={};local queries=0
for i,b in ipairs(config.bodies)do
 local p=reference[i];local object={}
 function object:is_valid()return true end
 function object:get_physics_comp()return{is_enabled=function()return true end}end
 function object:get_transform()
  return{transform_point=function(_,point)
   local center=core.add(p.a,core.mul(core.sub(p.b,p.a),.5+point.x/(2*b.halfHeight)))
   -- 前襟点相对腹部胶囊轴还有深度偏移，绑定姿态下局部 Z 与角色 Z 一致。
   return core.add(center,core.vec(0,0,point.z))
  end}
 end
 bodyObjects[b.entityGuid]=object
end
vans={find_object_by_guid=function(id)return bodyObjects[id]end,
 physics_query={sweep_sphere=function(_)queries=queries+1;return nil end},log=function(_)end}
local function instance()
 local offset=core.vec(0,0,0);local rotations={}
 local transform={transform_point=function(_,p)return core.add(p,offset)end,
  inverse_transform_point=function(_,p)return core.sub(p,offset)end}
 local object={get_transform=function()return transform end,get_anim_comp=function()
  return{set_quaternion=function(_,name,x,y,z,w)rotations[name]={x=x,y=y,z=z,w=w}end}
 end}
 local self=setmetatable({configuration='office_male_tie_config',diagnostics=false},{__index=C})
 function self:get_object()return object end
 self:on_start();self:on_enable()
 return self,function(x,y,z)offset=core.vec(x,y,z)end,rotations
end
local a,moveA,qa=instance();local b,moveB,qb=instance()
a:on_update(0);b:on_update(0)
assert(a.steps==0 and b.steps==0,'Zero delta integrated motion')
local initialX=config.points[1].x
for frame=1,360 do
 moveA(.08*math.sin(frame/35),0,0)
 a:on_update(frame%3==0 and 1/30 or 1/120)
 b:on_update(1/60)
end
assert(a.failures==0 and b.failures==0,'Ordinary motion could not satisfy constraints')
assert(a.maxLengthError<1e-4 and b.maxLengthError<1e-4,'Component length contract failed')
assert(a.points~=b.points and a.oldPoints~=b.oldPoints,'Instance motion state aliased')
assert(config.points[1].x==initialX,'Shared authoring configuration was modified')
local steps=a.steps;a:on_update(0);assert(a.steps==steps,'Pause changed integration count')
local resets=a.resets;moveA(1,0,0);a:on_update(1/60);assert(a.resets>resets,'Teleport did not reset')
a:on_disable();assert(a.points==nil and a.oldPoints==nil,'Disable kept mutable motion state')
a:on_enable();a:on_update(1/60);assert(a.points and a.failures==0,'Enable failed to initialize current anchor')
assert(qa.TieRotation0 and qb.TieRotation4 and queries>0,'Existing animation/query ports were not called')
-- 领结被碰撞体包住时整帧无解。只试一次，保留上一姿态，下一帧解放后继续积分。
local c,moveC,qc=instance()
c:on_update(1/60)
local pose,rotation,resetCount,sweeps=c.lastPose,qc.TieRotation4,c.resets,c.sweeps
assert(pose and rotation)
local front=assert(c:proxies().shirtFront,'Missing shirt contact profile')
for i=2,#pose.points do
 local point=pose.points[i]
 for j=2,#front do
  local u,v=front[j-1],front[j]
  if point.y<=u.y and point.y>=v.y then
   local z=u.z+(v.z-u.z)*(point.y-u.y)/(v.y-u.y)
   assert(point.z>=z-1e-7,'Tie fell behind the shirt front')
  end
 end
end
local fixed=config.points[1]
function c:proxies()return{{a=fixed,b=fixed,radius=.05}}end
moveC(.02,0,0);c:on_update(1/15)
assert(c.failures==1 and c.resets==resetCount and c.lastPose==pose and qc.TieRotation4==rotation)
assert(c.sweeps-sweeps<=15 and c.points[6]==c.oldPoints[6],'Repeated blocked solve or retained impulse')
c.proxies=nil;c:on_update(1/60)
assert(c.steps==2 and c.failures==1 and qc.TieRotation4~=rotation,'Tie did not recover on release')
print(string.format('OFFICE_TIE_COMPONENT_PASS steps=%d queries=%d resets=%d failures=%d',a.steps+b.steps,queries,a.resets,a.failures+b.failures))
return{Contract={}}
