-- 真实175/160 + camera_follow；角色就绪是受控CPU端口，不模拟原生GAF完成。
local root,project=assert(arg[1]),assert(arg[2])
package.path=root..'/Inputs/Scripts/?.lua;'..project..'/Scripts/?.lua;'..package.path
local state=require('leon_survival_state');local runtime=require('demohall_runtime');local interactions=require('interaction_manager')
local context=require('leon_interactions');local slice=require('slice_state');local follow=require('camera_follow')
local base=require('_torch175');local original={};for k,v in pairs(base.Driver)do original[k]=v end
local function load302()return dofile(root..'/Runtime/Scripts/b2_torch309.lua')end
local function near(a,b,e)assert(math.abs(a-b)<(e or 1e-8),tostring(a)..' ~= '..tostring(b))end
local function environment(options)
 local c={logs={},clock=0,inputWrites=0,keys={},rightTransitions=0,mouse={},actorLive=true,resolved=true,suppressed=false,renderer=false,intensity=0}
 runtime.reset();runtime.begin_game();interactions.reset();slice.contact=nil
 _G.__demohall_character_state={activeName='SurvivalCharacter',fullBodyActionActive=false,upperBodyAttackActive=false}
 state.weaponBusy=false;state.quickTurnActive=false;state.equipped=false;state.holding=false
 local actor={is_valid=function()return c.actorLive end,get_name=function()return'SurvivalCharacter'end,get_guid=function()return'actor302'end,
  get_transform=function()assert(c.actorLive);return{get_position=function()return{x=3.1,y=.055,z=1.25}end}end,
  get_cct_comp=function()assert(c.actorLive);return{get_capsule_state=function()return{crouched=false}end}end}
 local light={is_valid=function()return true end,get_spot_light_comp=function()return{get_intensity=function()return c.intensity end}end}
 local visual={is_valid=function()return true end,get_render_comp=function()return{is_enabled=function()return c.renderer end}end}
 local camera={get_resolved_view_forward=function()return c.F,c.resolved end,get_resolved_view_position=function()return c.C,c.resolved end,is_user_look_suppressed=function()return c.suppressed end}
 c.p={get_object=function()return actor end,characterName='SurvivalCharacter',phase='Holstered',actions={},inputReady=true,flashlightOn=false,flashlightIntensity=5,
  flashlightObject=light,flashlightVisualObject=visual,aimCamera=camera,torchWeight=0,torchGripWeight=0,torchAimWeight=0,torchAimReady=false,torchAimTargetValid=false,
  weaponKey='AimLoop',aimHeld=false,nativeLayers={},shotEpoch=0}
 local function transform(sign)return{transform_point=function(_,v)return{x=3.2+sign*v.z*c.F.x,y=1.4+sign*v.z*c.F.y,z=.8+sign*v.z*c.F.z}end}end
 light.get_transform=function()return transform(-1)end;visual.get_transform=function()return transform(-1)end
 local pistol=setmetatable({},{__index=c.p,__newindex=function()error('QA directly wrote pistol state')end});state.pistol=pistol
 c.nativeInput={marker='nativeInput'};c.store={input=c.nativeInput,log=function(t)c.logs[#c.logs+1]=t end,time_seconds=function()return c.clock end,find_object=function()return nil end,
  action=setmetatable({},{__index=function()return function()error('QA made GAF command')end end})}
 vans=setmetatable({},{__index=c.store,__newindex=function(_,k,v)if k=='input'then c.inputWrites=c.inputWrites+1 end;c.store[k]=v end})
 c.follow=follow.new();c.yaw=5.1569592676468;c.pitch=10.06773644180328
 function c:update_camera(dx,dy,dt)
  self.yaw,self.pitch=follow.update_look(self.follow,self.yaw,self.pitch,dx,dy,.12,true,45,45,dt)
  local position,rotation=follow.update(self.follow,{position={x=3.1,y=.055,z=1.25},name='SurvivalCharacter',ownerTransformId=1,distance=2.4,lookHeight=1.5,
   shoulderOffset=.93,yaw=self.yaw,pitch=self.pitch,aiming=true,grounded=true},dt,{sweep_sphere=function()return nil end,raycast=function()return nil end})
  self.C=position;local x,y=math.rad(rotation.x),math.rad(rotation.y);self.F={x=math.cos(y)*math.cos(x),y=math.sin(x),z=math.sin(y)*math.cos(x)}
 end
 c:update_camera(0,0,1/60)
 local m=load302();c.d=setmetatable({poseOnly=true},{__index=m.Driver});for k,v in pairs(options or {})do c.d[k]=v end
 function c:controller_port()
  if vans.input.is_key_pressed('H')then self.keys[#self.keys+1]='H';self.p.phase='Equipped';state.equipped=true;self.p.actions.equipped={index=1,generation=1}end
  local right=vans.input.is_mouse_button_down('RIGHT')
  if right and not self.previousRight then self.rightTransitions=self.rightTransitions+1 end;self.previousRight=right
  self.p.aimHeld=right
  if state.equipped and right then self.p.phase='Aiming';self.p.actions.aim={index=2,generation=1};state.holding=true else state.holding=false end
  if vans.input.is_key_pressed('L')then self.keys[#self.keys+1]='L';self.p.flashlightOn=not self.p.flashlightOn end
  local on=self.p.flashlightOn and self.p.phase=='Aiming';self.p.torchWeight=on and 1 or 0;self.p.torchGripWeight=on and(self.forceGrip or 1)or 0
  self.p.torchAimWeight=on and 1 or 0;self.p.torchAimReady=on;self.p.torchAimTargetValid=on;self.renderer=on;self.intensity=on and 5 or 0
 end
 function c:tick(dt,read)
  self.clock=self.clock+dt;self:controller_port();self.d:on_update(dt)
  if read~=false and self.p.aimHeld and not self.suppressed then
   local dx,dy=vans.input.get_mouse_delta();self.mouse[#self.mouse+1]={dx,dy};self:update_camera(dx,dy,dt)
   local x,y=vans.input.get_mouse_delta();near(x,0);near(y,0)
  end
 end
 function c:until_status(status)
  for _=1,600 do self:tick(1/60);if self.d.referenceStatus==status then return end;assert(not self.d.failed,'unexpected QA failure')end
  error('no status '..status)
 end
 return c
end
local total=0
local function test(name,fn)fn();total=total+1;for k,v in pairs(original)do assert(base.Driver[k]==v,'309 changed cached175 class '..k)end;print('PASS '..name)end
local function ticks(c,n,dt)for _=1,n do c:tick(dt or 1/60)end end
local function complete(c)
 for _=1,1100 do c:tick(1/60);assert(not c.d.failed,'unexpected QA failure');if c.d.b2Completed then return end end
 error('observation never completed')
end
local function logs(c,tag)for _,v in ipairs(c.logs)do if v:find(tag,1,true)then return true end end;return false end

test('independent class and deep fields after repeated dofile',function()
 local a,b=load302(),load302();assert(a~=b and a.Driver~=b.Driver and a.Driver~=base.Driver);a.Driver.__fields.b2TorchOn.default=false
 assert(b.Driver.__fields.b2TorchOn.default==true and base.Driver.__fields.b2TorchOn==nil)
end)
test('ON real input ports H RMB L one original175 mask and state-ready hold',function()
 local c=environment({b2TorchOn=true});c.d:on_start();local mask=vans.input;c.d:on_enable();assert(vans.input==mask and c.inputWrites==1)
 complete(c);assert(#c.keys==2 and c.keys[1]=='H'and c.keys[2]=='L'and c.rightTransitions==1 and c.p.flashlightOn)
 assert(logs(c,'READY_GAMEPLAY')and logs(c,'TDerived100=')and logs(c,'OBSERVATION_COMPLETE'));c.d:on_disable();assert(vans.input==c.nativeInput)
end)
test('OFF true initial dark separate Play never pulses L or transiently lights',function()
 local c=environment({b2TorchOn=false});c.d:on_start()
 for _=1,1100 do c:tick(1/60);assert(not c.p.flashlightOn and c.intensity==0 and not c.renderer);if c.d.b2Completed then break end end
 assert(c.d.b2Completed and #c.keys==1 and c.keys[1]=='H'and c.rightTransitions==1);c.d:on_disable()
end)
test('partial grip cannot be declared ready',function()
 local c=environment({b2TorchOn=true});c.forceGrip=.5;c.d:on_start();ticks(c,480);assert(not c.d.b2Ready)
 c.forceGrip=1;complete(c);c.d:on_disable()
end)
test('context or busy after ready fails and releases pending real inputs',function()
 local c=environment();c.d:on_start();complete(c);state.weaponBusy=true;c:tick(1/60);assert(c.d.failed and not c.d.right and c.d.pending==nil);state.weaponBusy=false;c.d:on_disable()
end)
test('invalid owner cannot read transforms or announce ready',function()
 local c=environment();c.d:on_start();c.actorLive=false;ticks(c,4);assert(not c.d.b2Ready);c.d:on_disable()
end)
test('live Stop reenable same VM restores input only when owned and no class mutation',function()
 local c=environment();c.d:on_start();complete(c);local old=vans.input;c.d:on_disable();assert(vans.input==c.nativeInput)
 c.p.phase='Holstered';c.p.actions={};c.p.flashlightOn=false;c.p.torchWeight=0;c.p.torchGripWeight=0;c.p.torchAimWeight=0;c.p.aimHeld=false;c.renderer=false;c.intensity=0;state.equipped=false;state.holding=false
 c.d:on_enable();assert(vans.input~=old and c.inputWrites==3 and not c.d.b2Completed);complete(c);c.d:on_destroy();assert(vans.input==c.nativeInput)
end)
test('foreign replacement owner survives stale disable',function()
 local c=environment();c.d:on_start();local foreign={};vans.input=foreign;c.d:on_disable();assert(vans.input==foreign)
end)
test('refuse a second shim before any owner installation',function()
 local c=environment();vans.input=setmetatable({},{__index={}});local writes=c.inputWrites;assert(not pcall(function()c.d:on_start()end));assert(c.inputWrites==writes)
end)
test('9.719 load delta cannot skip initial continuous readiness',function()
 local c=environment();c.d:on_start();c:tick(9.719);assert(c.d.case=='initial_off'and #c.keys==0 and c.d.stableTime==0 and not c.d.failed)
 ticks(c,60);assert(c.d.case=='initial_off'and #c.keys==0);ticks(c,10);assert(c.d.case=='equip'and not c.d.failed);c.d:on_disable()
end)
test('zero mouse and no WASD shot reload or Context input',function()
 local c=environment();c.d:on_start();complete(c);for _,a in ipairs(c.mouse)do near(a[1],0);near(a[2],0)end
 assert(not vans.input.is_key_down('W')and not vans.input.is_key_pressed('F')and not vans.input.is_mouse_button_pressed('LEFT'));c.d:on_disable()
end)
test('actual runtime audit uses physical tail to lens front and reports coaxis zero',function()
 local c=environment();c.d:on_start();complete(c);local count=0
 for _,line in ipairs(c.logs)do
  local value=line:match('meshSpotDeg=([%d%.%-]+)')
  if value then assert(line:find('visualAxisBasis=tailToLensMinusZ',1,true));near(tonumber(value),0,1e-5);count=count+1 end
 end
 assert(count>=3);c.d:on_disable()
end)
test('both exact route C F T from real camera_follow Lua',function()
 vans.action.query_actions=function()return{}end -- 只读已有GAF相机反馈查询不是写命令。
 for _,row in ipairs({{id='outside',P={3.1,.055,1.25},yaw=5.1569592676468,pitch=10.06773644180328},{id='receipt',P={4.8,.04,-4},yaw=-178.93973664803713,pitch=26.778968979534092}})do
  local st=follow.new();local C,rot=follow.update(st,{position={x=row.P[1],y=row.P[2],z=row.P[3]},name='SurvivalCharacter',ownerGuid='actor309',ownerTransformId=1,distance=2.4,lookHeight=1.5,shoulderOffset=.93,yaw=row.yaw,pitch=row.pitch,aiming=true,grounded=true},1/60,{sweep_sphere=function()return nil end,raycast=function()return nil end})
  local a,b=math.rad(rot.x),math.rad(rot.y);local F={x=math.cos(b)*math.cos(a),y=math.sin(a),z=math.sin(b)*math.cos(a)}
  local path=assert(arg[3],'separate result output required')..'/camera_math_'..row.id..'.lua';local f=assert(io.open(path,'w'));f:write(string.format('return {C={x=%.17g,y=%.17g,z=%.17g},F={x=%.17g,y=%.17g,z=%.17g},T={x=%.17g,y=%.17g,z=%.17g}}\n',C.x,C.y,C.z,F.x,F.y,F.z,C.x+100*F.x,C.y+100*F.y,C.z+100*F.z));f:close()
  print(string.format('CAMERA_MATH309 %s C=%.9f,%.9f,%.9f F=%.9f,%.9f,%.9f T=%.9f,%.9f,%.9f',row.id,C.x,C.y,C.z,F.x,F.y,F.z,C.x+100*F.x,C.y+100*F.y,C.z+100*F.z))
 end
end)
print('CPU_309_CONTRACT_PASS tests='..total..' actual175160AndCameraFollow=true nativeGafAndVisualAcceptance=false')
