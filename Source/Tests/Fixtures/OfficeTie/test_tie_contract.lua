-- 通过引擎已有 Lua Inspector 的执行入口运行生产约束模块，检查外部几何合同。
local core=require('constrained_tie_core')
local config=require('office_male_tie_config')
local bodies=require('tie_contract_bodies')
local total,maxError,minGap=0,0,math.huge
for _,fps in ipairs({30,60,120})do
 local side=0
 for frame=1,fps*12 do
  local t=frame/fps;local predicted={config.points[1]}
  for i=2,6 do
   local p=config.points[i]
   predicted[i]=core.vec(p.x+.10*math.sin(t*3.1)*(i-1)/5,p.y,p.z+.07*math.sin(t*2.7)*(i-1)/5)
  end
  local proxies={};for i,p in ipairs(bodies)do proxies[i]=p end
  -- 动态横穿垂片的胶囊，检验段中及边缘，不能只检查点的距离。
  if t>3 and t<8 then
   proxies[#proxies+1]={a=core.vec(.14*math.sin(t*1.7),-.23,.13),b=core.vec(.14*math.sin(t*1.7),-.32,.13),radius=.033}
  end
  local solved=assert(core.solve(config,predicted,proxies,side),'No feasible constrained tie pose at '..fps..' fps frame '..frame)
  side=solved.side
  assert(solved.clearance>=-1e-7,'Body collision constraint failed')
  local rotations=core.rotations(config,solved)
  for i,L in ipairs(config.lengths)do
   local error=math.abs(core.length(core.sub(solved.points[i+1],solved.points[i]))-L)
   assert(error<1e-4,'Hard segment length failed');maxError=math.max(maxError,error)
   local q=rotations[i];assert(math.abs(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w-1)<1e-8,'Quaternion invalid')
   -- 完整 quaternion 对宽度轴的作用，各截面必须给出同一个宽度方向。
   local width=core.vec(1-2*(q.y*q.y+q.z*q.z),2*(q.x*q.y+q.w*q.z),2*(q.x*q.z-q.w*q.y))
   local common=core.vec(math.cos(side),math.sin(side),0)
   assert(core.length(core.sub(width,common))<1e-8,'Cross-section axial twist appeared')
  end
  minGap=math.min(minGap,solved.clearance);total=total+1
 end
end
print(string.format('OFFICE_TIE_CPU_PASS frames=%d maximumLengthError=%.12f minimumClearance=%.9f',total,maxError,minGap))
return{Contract={}}
