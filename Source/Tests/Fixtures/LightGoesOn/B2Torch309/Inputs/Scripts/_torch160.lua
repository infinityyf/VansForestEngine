-- 原生输入回放候选：只替换 vans.input；不写角色阶段、动画权重、GAF、灯或场景。
-- update 是本脚本更新次数，不是截图工具的 accepted-frame 计数。
local state=require('leon_survival_state')
local runtime=require('demohall_runtime')
local interactions=require('interaction_manager')
local context=require('leon_interactions')
local slice=require('slice_state')
local D={__fields={poseOnly={type='bool',default=false}}}
local function off()return false end
local function zero()return 0 end
local function pair()return 0,0 end
local function valid(o)return o and o.is_valid and o:is_valid()end
local function fmt(p)return p and string.format('%.4f,%.4f,%.4f',p.x,p.y,p.z)or '-'end
local function distance(a,b)
 if not a or not b then return 0 end
 local x,y,z=a.x-b.x,a.y-b.y,a.z-b.z;return math.sqrt(x*x+y*y+z*z)
end
local function snapshot()
 local p=state.pistol
 local o=p and p.get_object and p:get_object()
 local light=valid(o) and valid(p.flashlightObject) and p.flashlightObject:get_spot_light_comp()
 local render=valid(o) and valid(p.flashlightVisualObject) and p.flashlightVisualObject:get_render_comp()
 local motor=valid(o) and o:get_cct_comp()
 local cap=motor and motor:get_capsule_state()
 return {p=p,phase=p and p.phase or '-',weight=p and p.torchWeight or -1,request=p and p.flashlightOn==true or false,
  intensity=light and light:get_intensity()or -1,renderer=render and render:is_enabled()or false,hasVisual=render~=nil and render~=false,
  position=valid(o) and o:get_transform():get_position()or nil,crouched=cap and cap.crouched==true or false,
  epoch=p and p.shotEpoch or 0,ready=p and p.inputReady==true or false}
end
function D:record(event,detail,s)
 s=s or snapshot()
 vans.log(string.format('[Torch158] event=%s case=%s update=%d t=%.4f caseT=%.4f phase=%s torchWeight=%.6f request=%s intensity=%.6f rendererEnabled=%s visualValid=%s weaponBusy=%s quickTurn=%s crouchState=%s crouchCCT=%s baseA=%s shotEpoch=%d pos=%s %s',
  event,self.case or '-',self.frame or 0,self.t or 0,(self.t or 0)-(self.caseStart or 0),s.phase,s.weight,tostring(s.request),s.intensity,tostring(s.renderer),tostring(s.hasVisual),
  tostring(state.weaponBusy==true),tostring(state.quickTurnActive==true),tostring(state.crouching==true),tostring(s.crouched),tostring(state.baseA),s.epoch,fmt(s.position),detail or ''))
end
local function neutral(self)
 self.pending=nil;self.right=false;self.held={}
end
function D:fail(reason)
 if self.failed then return end
 self.failed=true;neutral(self);self:record('FAIL','reason='..reason)
end
function D:pulse(kind,key)
 if self.pending then self:fail('上一个输入尚未被真实控制器读取');return end
 self.inputSerial=self.inputSerial+1;self.sent=true
 self.pending={kind=kind,key=key,serial=self.inputSerial}
 self:record('QUEUE',string.format('input=%s:%s serial=%d',kind,key,self.inputSerial))
end
local function consume(self,kind,key)
 local q=self.pending
 if self.failed or self.done or not q or q.kind~=kind or q.key~=key then return false end
 self.pending=nil;self.lastInputFrame=self.frame;self.lastInputTime=self.t
 self:record('INPUT',string.format('input=%s:%s serial=%d',kind,key,q.serial))
 return true
end
local function common(s)
 local c=_G.__demohall_character_state or {}
 return s.p and s.ready and runtime.is_gameplay_mode() and s.p.characterName==c.activeName
  and not state.weaponBusy and not state.quickTurnActive and not c.fullBodyActionActive and not c.upperBodyAttackActive
  and not interactions.is_busy() and not context.is_busy() and not context.is_pose_restoring() and slice.contact==nil
end
local function aiming(s)
 local p=s.p;local n=p and p.nativeLayers or {}
 return common(s) and s.phase=='Aiming' and p.actions and p.actions.equipped and p.actions.aim
  and state.holding and (p.cooldown or 0)<=0 and not n.shotActive and not n.shotReturning
end
local function carrying(s)
 return common(s) and s.phase=='Equipped' and s.p.actions and s.p.actions.equipped
end
local function dark(s)return s.hasVisual and s.intensity==0 and not s.renderer end
local function zero_dark(s)return dark(s) and s.weight>=0 and s.weight<=.0001 end
local function lit(s)
 return s.hasVisual and s.request and s.renderer and s.weight>=.9999
  and s.intensity>0 and math.abs(s.intensity-(s.p.flashlightIntensity or 5))<.01
end
function D:stable(condition,seconds,dt)
 self.stableTime=condition and self.stableTime+dt or 0
 return self.stableTime>=seconds
end
local definitions={
 {'initial_off',5},{'equip',7},{'aim',4},{'light_on',3},{'light_off',2},{'rapid_double',2},{'reopen',3},
 {'shot_1',4},{'shot_2',4},{'reload_yield',7},{'quick_turn_yield',5},{'crouch',5},{'crouch_move',4},
 {'stand',4},{'short_wasd',4},{'lower_aim',3},{'reaim_before_holster',3},{'holster',5},{'reequip',7},{'reaim',4},{'relight',3},{'final_hold',48}}
function D:enter(index)
 local s=snapshot();self.index=index;self.case=definitions[index][1];self.caseStart=self.t
 self.stableTime=0;self.sent=false;self.sawAction=false;self.sawYield=false;self.moveStart=nil;self.travel=0;self.maxDisplacement=0
 self.epochBefore=s.epoch;self.rapidStep=0
 if self.case=='aim' or self.case=='reaim' or self.case=='reaim_before_holster' then self.right=true end
 if self.case=='equip' or self.case=='reequip' or self.case=='holster' or self.case=='lower_aim' then self.right=false end
 self.held={};self.moveLeaseTime=nil;self.moveInterrupted=false;self.moveLeg=nil;self.movePhase=nil
 self:record('BEGIN','deadlineSeconds='..definitions[index][2]..' poseOnly='..tostring(self.poseOnly==true),s)
end
function D:next_case(detail)
 self:record('PASS',detail or '')
 if self.poseOnly and self.case=='light_on' then self:enter(#definitions) else self:enter(self.index+1) end
end
-- 每次输入采样都检查引擎累计游戏时间，读回长帧不能沿用上一帧held。
-- 这只约束QA输入，不截断引擎dt，不改物理、角色速度或运动意图。
local MOVE_LEASE_SECONDS=.06
local function movement_key(self,key)
 if self.failed or not self.held[key] then return false end
 local age=vans.time_seconds()-(self.moveLeaseTime or -math.huge)
 if age<0 or age>MOVE_LEASE_SECONDS then
  self.held={};self.moveInterrupted=true
  self:record('MOVE_LEASE_EXPIRED',string.format('clockAge=%.6f key=%s; movement keys released before controller sample',age,key))
  return false
 end
 return true
end
local function movement(self,s,dt,legs,minimumTravel)
 if not self.moveStart then
  self.moveStart=s.position;self.previousPosition=s.position;self.moveLeg=1;self.movePhase='drive';self.legStart=s.position
  self:record('MOVE_LEG_BEGIN',string.format('leg=1 key=%s targetMeters=%.3f',legs[1][1],legs[1][2]),s)
 end
 local stepDistance=distance(s.position,self.previousPosition)
 self.travel=self.travel+stepDistance;self.previousPosition=s.position
 self.maxDisplacement=math.max(self.maxDisplacement,distance(s.position,self.moveStart))
 if self.maxDisplacement>1.0 then self:fail('短距离移动离起点超过1米，已释放移动输入');return false end
 local leg=legs[self.moveLeg]
 local legDistance=distance(s.position,self.legStart)
 if dt>MOVE_LEASE_SECONDS then self.moveInterrupted=true end
 if self.moveInterrupted or leg and legDistance>=leg[2] then
  if self.movePhase=='drive' then self:record('MOVE_STOP',string.format('leg=%d actualMeters=%.4f interrupted=%s',self.moveLeg,legDistance,tostring(self.moveInterrupted)),s)end
  self.movePhase='settle';self.held={};self.moveLeaseTime=nil
 end
 if not leg then
  self.held={};self.moveLeaseTime=nil
  return self:stable(self.travel>=minimumTravel and not state.moving and stepDistance<.003 and aiming(s) and lit(s),.45,math.min(dt,.05))
 end
 if self.movePhase=='settle' then
  self.held={};self.moveLeaseTime=nil
  if self:stable(not state.moving and stepDistance<.003 and aiming(s) and lit(s),.12,math.min(dt,.05))then
   self.stableTime=0;self.moveInterrupted=false
   if legDistance>=leg[2] then
    self:record('MOVE_LEG_PASS',string.format('leg=%d key=%s targetMeters=%.3f actualMeters=%.4f maxDisplacement=%.4f',self.moveLeg,leg[1],leg[2],legDistance,self.maxDisplacement),s)
    self.moveLeg=self.moveLeg+1;self.legStart=s.position
    local nextLeg=legs[self.moveLeg]
    if nextLeg then self:record('MOVE_LEG_BEGIN',string.format('leg=%d key=%s targetMeters=%.3f',self.moveLeg,nextLeg[1],nextLeg[2]),s)end
   end
   self.movePhase='drive'
  end
 elseif aiming(s) and lit(s) then
  self.held={[leg[1]]=true};self.moveLeaseTime=vans.time_seconds()
 else self.held={};self.moveLeaseTime=nil end
 return false
end
local function install(self)
 if self.mask then return end
 assert(type(vans.time_seconds)=='function','158 input lease requires existing vans.time_seconds API')
 self.t=0;self.frame=0;self.inputSerial=0;self.failed=false;self.done=false;self.nextPeriodic=0;self.lastInputFrame=-1
 neutral(self);self.native=assert(vans.input);local d=self
 self.mask=setmetatable({
  is_key_pressed=function(k)return consume(d,'key',k)end,
  is_mouse_button_pressed=function(k)return consume(d,'mouse',k)end,
  is_key_down=function(k)return movement_key(d,k)end,
  is_mouse_button_down=function(k)return not d.failed and k=='RIGHT' and d.right end,
  is_key_released=off,is_mouse_button_released=off,
  get_mouse_delta=pair,get_scroll_delta=pair,get_mouse_position=pair,get_ui_mouse_position=pair,
  is_gamepad_connected=off,is_gamepad_button_down=off,is_gamepad_button_pressed=off,
  is_gamepad_button_released=off,get_gamepad_axis=zero
 },{__index=self.native})
 vans.input=self.mask;self:enter(1)
 self:record('INSTALLED','scope=input-only noContextTarget=true updateIsNotAcceptedFrame=true watchdogSeconds=48')
end
D.on_start=install;D.on_enable=install
function D:on_update(dt)
 if vans.input~=self.mask then self:fail('输入shim所有权被其他脚本替换');return end
 self.frame=self.frame+1;dt=math.max(0,dt or 0);self.t=self.t+dt
 local s=snapshot()
 if self.t>=self.nextPeriodic then self:record('SAMPLE','',s);self.nextPeriodic=self.t+.75 end
 if self.failed or self.done then return end
 if self.t>48 then self:fail('总时长超过48秒；当前case未完成，不宣称覆盖');return end
 if self.t-self.caseStart>definitions[self.index][2] then self:fail('当前case未在期限内达到真实就绪条件');return end
 local name=self.case
 if name=='initial_off' then
  if self:stable(common(s) and s.phase=='Holstered' and not s.request and zero_dark(s),1.1,dt)then self:next_case('初始零权重、灯关和模型隐藏已观察')end
 elseif name=='equip' or name=='reequip' then
  if not self.sent and common(s) and s.phase=='Holstered'then self:pulse('key','H')end
  if self.sent and self:stable(carrying(s) and not s.request and zero_dark(s),.55,dt)then self:next_case('真实装备流程完成')end
 elseif name=='aim' or name=='reaim' or name=='reaim_before_holster' then
  if self:stable(aiming(s),.65,dt)then self:next_case('右键按住；真实Aiming及aim句柄已就绪')end
 elseif name=='light_on' or name=='reopen' or name=='relight' then
  if not self.sent and aiming(s) and not s.request then self:pulse('key','L')end
  if self.sent and self:stable(aiming(s) and lit(s),1.1,dt)then self:next_case('实际Spot强度和Renderer均已打开')end
 elseif name=='light_off' then
  if not self.sent and aiming(s) and lit(s)then self:pulse('key','L')end
  if self.sent and self:stable(not s.request and zero_dark(s),.55,dt)then self:next_case('普通关闭已退回零权重')end
 elseif name=='rapid_double' then
  if self.rapidStep==0 and aiming(s) and not s.request and zero_dark(s)then
   self:pulse('key','L');self.rapidStep=1
  elseif self.rapidStep==1 and s.request and not self.pending then
   if s.weight>=.9999 then self:fail('第一次L已完成举灯；本次未覆盖过渡中快速双按');return end
   if self.frame>self.lastInputFrame then
    self:record('RAPID_SECOND','firstRaiseWeight='..s.weight,s);self:pulse('key','L');self.rapidStep=2
   end
  elseif self.rapidStep==2 and self:stable(not s.request and zero_dark(s),.65,dt)then
   self:next_case('两次真实L；第二次发生在举灯过渡内；最终关闭')
  end
 elseif name=='shot_1' or name=='shot_2' then
  if not self.sent and aiming(s) and lit(s)then self:pulse('mouse','LEFT')end
  if s.epoch>self.epochBefore then self.sawAction=true end
  if s.epoch>self.epochBefore+1 then self:fail('一个射击case出现多次真实射击序号');return end
  if self.sawAction and self:stable(aiming(s) and lit(s),.65,dt)then self:next_case('真实shotEpoch增加1；射击和回姿结束')end
 elseif name=='reload_yield' then
  if not self.sent and aiming(s) and lit(s)then self:pulse('key','R')end
  if self.sent and state.weaponBusy and s.phase=='Reloading'then
   self.sawAction=true
   if zero_dark(s) and not self.sawYield then self.sawYield=true;self:record('YIELD_OBSERVED','真实装填阶段已灭灯、藏模型并清权重',s)end
  end
  if self.sawAction and self.sawYield and self:stable(aiming(s) and lit(s),1,dt)then self:next_case('真实装填及灯姿恢复完成')end
 elseif name=='quick_turn_yield' then
  if not self.sent and aiming(s) and lit(s)then self:pulse('key','Q')end
  if self.sent and state.quickTurnActive then
   self.sawAction=true
   if zero_dark(s) and not self.sawYield then self.sawYield=true;self:record('YIELD_OBSERVED','真实快转阶段已灭灯、藏模型并清权重',s)end
  end
  if self.sawAction and self.sawYield and self:stable(aiming(s) and lit(s),.95,dt)then self:next_case('真实快转及灯姿恢复完成')end
 elseif name=='crouch' then
  if not self.sent and aiming(s) and not state.crouching and not s.crouched then self:pulse('key','LEFT_CONTROL')end
  local base=tostring(state.baseA)
  if self.sent and self:stable(state.crouching and s.crouched and not base:find('CrouchStart',1,true) and aiming(s) and lit(s),.7,dt)then self:next_case('CCT、角色状态及蹲姿过渡已完成')end
 elseif name=='crouch_move' then
  if not state.crouching or not s.crouched then self:fail('蹲走期间实际蹲姿丢失');return end
  if movement(self,s,dt,{{'W',.12},{'S',.12}},.18)then self:next_case(string.format('actualTravel=%.4f maxDisplacement=%.4f',self.travel,self.maxDisplacement))end
 elseif name=='stand' then
  if not self.sent and aiming(s) and state.crouching and s.crouched then self:pulse('key','LEFT_CONTROL')end
  local base=tostring(state.baseA)
  if self.sent and self:stable(not state.crouching and not s.crouched and not base:find('CrouchEnd',1,true) and aiming(s) and lit(s),.75,dt)then self:next_case('CCT、角色状态及站起过渡已完成')end
 elseif name=='short_wasd' then
  if movement(self,s,dt,{{'W',.10},{'A',.10},{'S',.10},{'D',.10}},.35)then self:next_case(string.format('actualTravel=%.4f maxDisplacement=%.4f',self.travel,self.maxDisplacement))end
 elseif name=='lower_aim' then
  if self:stable(carrying(s) and not s.p.actions.lower and lit(s),.55,dt)then self:next_case('真实释放右键，WP_AimEnd事件完成GAF收瞄；未等待15秒超时')end
 elseif name=='holster' then
  if not self.sent and common(s) and s.phase~='Holstered'then self:pulse('key','H')end
  if self.sent and self:stable(common(s) and s.phase=='Holstered' and not s.p.actions.equipped and not s.request and zero_dark(s),.8,dt)then self:next_case('真实收枪；请求清除、模型隐藏、Spot为零')end
 elseif name=='final_hold' then
  if not aiming(s) or not lit(s)then self:fail('最终停留时灯姿不再就绪');return end
  if self.t>=35 then self.done=true;self.pending=nil;self.held={};self:record('DONE',self.poseOnly and '姿态轮保持完成；未覆盖后续功能；由外部Stop' or '全部输入case完成；仅此后允许功能轮最终静态抓图；由外部Stop')end
 end
end
local function release(self)
 if self.mask and vans.input==self.mask then vans.input=self.native end
 self.mask=nil;self.native=nil;neutral(self)
end
D.on_disable=release;D.on_destroy=release
return {Driver=D}
