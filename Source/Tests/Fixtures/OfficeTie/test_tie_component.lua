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
   return core.add(p.a,core.mul(core.sub(p.b,p.a),.5+point.x/(2*b.halfHeight)))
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
print(string.format('OFFICE_TIE_COMPONENT_PASS steps=%d queries=%d resets=%d failures=%d',a.steps+b.steps,queries,a.resets,a.failures+b.failures))
return{Contract={}}
