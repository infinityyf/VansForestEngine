-- B2隔离起点观察：只复用175的唯一输入mask，H/右键/L仍由真实Pistol消费。
-- 不写生产Transform、AimTarget、动画权重、灯、Renderer或GAF；READY仅是观察就绪。
local base=require('_torch175')
local state=require('leon_survival_state')
local runtime=require('demohall_runtime')
local interactions=require('interaction_manager')
local context=require('leon_interactions')
local slice=require('slice_state')
local function clone(v)if type(v)~='table'then return v end;local q={};for k,x in pairs(v)do q[k]=clone(x)end;return q end
local D={};for k,v in pairs(base.Driver)do D[k]=k=='__fields'and clone(v)or v end
local mod={};for k,v in pairs(base)do mod[k]=v end;mod.Driver=D
for k,v in pairs({b2TorchOn={type='bool',default=true},b2Route={type='string',default='outside'},
 b2ExpectedX={type='float',default=3.1},b2ExpectedY={type='float',default=.055},b2ExpectedZ={type='float',default=1.25},
 b2TargetX={type='float',default=3.0058311716716664},b2TargetY={type='float',default=1.0028255208333332},b2TargetZ={type='float',default=-1.6885895182333333}})do D.__fields[k]=v end
local start,update,disable,nextCase,baseStable=base.Driver.on_start,base.Driver.on_update,base.Driver.on_disable,base.Driver.next_case,base.Driver.stable
local function valid(o)return o and o.is_valid and o:is_valid()end
local function vec(x,y,z)return{x=x,y=y,z=z}end
local function add(a,b,k)return vec(a.x+k*b.x,a.y+k*b.y,a.z+k*b.z)end
local function sub(a,b)return add(a,b,-1)end
local function dot(a,b)return a.x*b.x+a.y*b.y+a.z*b.z end
local function unit(a)local n=math.sqrt(dot(a,a));return n>1e-8 and vec(a.x/n,a.y/n,a.z/n)or nil end
local function fmt(a)return a and string.format('%.9f,%.9f,%.9f',a.x,a.y,a.z)or '-'end
local function angle(a,b)return a and b and math.deg(math.acos(math.max(-1,math.min(1,dot(a,b)))))or -1 end
local function sample(self)
 local p=state.pistol;local o=p and p.get_object and p:get_object();if not valid(o)then return nil end
 local lp=p.flashlightObject;local vp=p.flashlightVisualObject
 if not valid(lp)or not valid(vp)or not p.aimCamera then return nil end
 local light=lp:get_spot_light_comp();local renderer=vp:get_render_comp();if not light or not renderer then return nil end
 local camera=p.aimCamera;local f,ok=camera:get_resolved_view_forward();local c,pk=camera:get_resolved_view_position();if not ok or not pk then return nil end
 local pos=o:get_transform():get_position();local expected=vec(self.b2ExpectedX,self.b2ExpectedY,self.b2ExpectedZ)
 return{p=p,o=o,camera=camera,pos=pos,C=c,F=f,T=add(c,f,100),intensity=light:get_intensity(),visible=renderer:is_enabled(),drift=math.sqrt(dot(sub(pos,expected),sub(pos,expected)))}
end
local function ready(self,s)
 if not s or not runtime.is_gameplay_mode()then return false end
 local p=s.p;local c=_G.__demohall_character_state or {};local n=p.nativeLayers or {}
 if p.characterName~=c.activeName or c.fullBodyActionActive or c.upperBodyAttackActive or state.weaponBusy or state.quickTurnActive
  or interactions.is_busy()or context.is_busy()or context.is_pose_restoring()or slice.contact~=nil or s.camera:is_user_look_suppressed()then return false end
 if p.phase~='Aiming'or not p.inputReady or not p.aimHeld or p.weaponKey~='AimLoop'or not state.holding or not state.equipped
  or not p.actions or not p.actions.aim or not p.actions.equipped or n.shotActive or n.shotReturning or s.drift>.20 then return false end
 if self.b2TorchOn then return p.flashlightOn and(p.torchWeight or 0)>=.9999 and(p.torchGripWeight or 0)>=.9999
  and(p.torchAimWeight or 0)>=.9999 and p.torchAimReady and p.torchAimTargetValid and s.visible and math.abs(s.intensity-(p.flashlightIntensity or 5))<.01 end
 return not p.flashlightOn and(p.torchWeight or -1)>=0 and p.torchWeight<=.0001 and(p.torchGripWeight or -1)>=0 and p.torchGripWeight<=.0001
  and(p.torchAimWeight or -1)>=0 and p.torchAimWeight<=.0001 and not s.visible and s.intensity==0
end
local function audit(self,event,s)
 s=s or sample(self);if not s then vans.log('[B2Torch309] event='..event..' route='..tostring(self.b2Route)..' actualSample=false');return end
 local p=s.p;local t=p.flashlightObject:get_transform();local lens=t:transform_point(vec(0,0,0));local axis=unit(sub(t:transform_point(vec(0,0,-1)),lens))
 -- 实际GLB的Lens在Z≈0，Body尾端在Z=.172；可见前向为tail→lens(−Z)。
 local vt=p.flashlightVisualObject:get_transform();local va=vt:transform_point(vec(0,0,0));local vb=vt:transform_point(vec(0,0,.172));local visualAxis=unit(sub(va,vb))
 local target=vec(self.b2TargetX,self.b2TargetY,self.b2TargetZ);local d=sub(target,lens);local along=dot(d,axis);local miss=math.sqrt(math.max(0,dot(d,d)-along*along));local gunAxis
 if valid(p.weaponObject)then local gt=p.weaponObject:get_transform();local go=gt:transform_point(vec(0,0,0));gunAxis=unit(sub(gt:transform_point(vec(-1,0,0)),go))end
 vans.log(string.format('[B2Torch309] event=%s route=%s on=%s update=%d qaT=%.4f phase=%s request=%s p=%.6f g=%.6f aim=%.6f I=%.6f visible=%s pos=%s drift=%.6f C=%s F=%s TDerived100=%s targetIsParameterReadback=false lens=%s axis=%s visualAxis=%s visualAxisBasis=tailToLensMinusZ span=%.6f meshSpotDeg=%.6f axisAimDeg=%.6f gunAxis=%s gunTorchDeg=%.6f roi=%s roiRange=%.6f roiMiss=%.6f roiAngleDeg=%.6f nativeVisualAccepted=false',
  event,tostring(self.b2Route),tostring(self.b2TorchOn),self.frame or 0,self.t or 0,tostring(p.phase),tostring(p.flashlightOn),p.torchWeight or -1,p.torchGripWeight or -1,p.torchAimWeight or -1,s.intensity,tostring(s.visible),fmt(s.pos),s.drift,fmt(s.C),fmt(s.F),fmt(s.T),fmt(lens),fmt(axis),fmt(visualAxis),math.sqrt(dot(sub(vb,va),sub(vb,va))),angle(axis,visualAxis),angle(axis,unit(sub(s.T,lens))),fmt(gunAxis),angle(gunAxis,axis),fmt(target),along,miss,angle(axis,unit(d))))
end
function D:next_case(detail)
 if(self.case=='aim'and not self.b2TorchOn)or(self.case=='light_on'and self.b2TorchOn)then
  self:record('PASS',detail or '');self.b2Holding=true;self.b2ReadyTime=0;self.b2HoldTime=0;self.case='b2_observation';self.pending=nil;self.held={};self.right=true
  audit(self,'WAIT_ACTUAL_STABLE');return
 end
 return nextCase(self,detail)
end
function D:stable(condition,seconds,dt)
 if self.case=='initial_off'and dt>.1 then self.stableTime=0;return false end
 return baseStable(self,condition,seconds,dt)
end
local function install(self)
 if self.mask then return end
 for k,v in pairs(D.__fields)do if self[k]==nil then self[k]=v.default end end
 assert(self.b2Route=='outside'or self.b2Route=='receipt','309 route must be outside/receipt')
 local mt=getmetatable(assert(vans.input));assert(not(mt and mt.__index),'309 refuses another QA input owner')
 self.poseOnly=true;self.b2Holding=false;self.b2ReadyTime=0;self.b2HoldTime=0;self.b2Ready=false;self.b2Completed=false;self.b2Released=false;self.b2NextAudit=0
 start(self);assert(vans.input==self.mask,'175 single input mask not installed')
 audit(self,'INSTALLED');vans.log('[B2Torch309] inputOwner=original175 scope=independentSpawnFixture notContinuousTraversal=true')
end
D.on_start=install;D.on_enable=install
function D:on_update(dt)
 if self.b2Released then return end
 if vans.input~=self.mask then self:fail('309 lost sole175 input owner');return end
 -- 加载长帧不是连续观察。仅QA尚未arming时忽略该观察间隔，不截断引擎/角色dt。
 if self.case=='initial_off'and(dt or 0)>.1 then self.frame=self.frame+1;self.stableTime=0;self:record('ARMING_DISCONTINUITY','loadDtExcludedFromQaObservation='..dt);return end
 if not self.b2Holding then update(self,dt);return end
 self.frame=self.frame+1;self.t=self.t+math.max(0,dt or 0);local s=sample(self)
 if self.failed then return end
 if self.t>48 then self:fail('309 bounded observation exceeded48seconds; external Stop required');return end
 if not ready(self,s)then self.b2ReadyTime=0;if self.b2Ready then audit(self,'READINESS_LOST',s);self:fail('309 actual Aiming/light/position changed during hold')end;return end
 self.b2ReadyTime=(dt or 0)<=.1 and self.b2ReadyTime+math.max(0,dt or 0)or 0
 if not self.b2Ready and self.b2ReadyTime>=.55 then self.b2Ready=true;audit(self,'READY_GAMEPLAY',s)end
 if self.b2Ready then
  self.b2HoldTime=(dt or 0)<=.1 and self.b2HoldTime+math.max(0,dt or 0)or 0
  if self.t>=self.b2NextAudit then audit(self,'HELD',s);self.b2NextAudit=self.t+.75 end
  if not self.b2Completed and self.b2HoldTime>=3 then self.b2Completed=true;audit(self,'OBSERVATION_COMPLETE',s)end
 end
end
local function release(self)
 self.b2Released=true;disable(self)
end
D.on_disable=release;D.on_destroy=release
return mod
