-- 302只给175原input mask提供一次鼠标输入；不写相机/角色Transform、姿态、权重或GAF。
local base=require('_torch175')
local state=require('leon_survival_state')
local runtime=require('demohall_runtime')
local interactions=require('interaction_manager')
local context=require('leon_interactions')
local slice=require('slice_state')
local function clone(value)
 if type(value)~='table'then return value end
 local out={};for k,v in pairs(value)do out[k]=clone(v)end;return out
end
local D={};for k,v in pairs(base.Driver)do D[k]=k=='__fields'and clone(v)or v end
local mod={};for k,v in pairs(base)do mod[k]=v end;mod.Driver=D
for k,v in pairs({poseOnly={type='bool',default=true},referenceAimEnabled={type='bool',default=true},
 referenceMouseTotalX={type='float',default=32.376},referenceMouseTotalY={type='float',default=-20.119},
 referenceMouseSamples={type='int',default=12,min=12,max=12},referenceReadySeconds={type='float',default=.35,min=.1,max=5},
 referenceSettleSeconds={type='float',default=.35,min=.1,max=5},referenceMouseLeaseSeconds={type='float',default=.1,min=.01,max=.25},
 referenceAuditSeconds={type='float',default=1,min=.1,max=10}})do D.__fields[k]=v end
local start,update,disable=base.Driver.on_start,base.Driver.on_update,base.Driver.on_disable
local function valid(o)return o and o.is_valid and o:is_valid()end
local function finite(n)return type(n)=='number'and n==n and math.abs(n)<math.huge end
local function fmt(v)return v and string.format('%.9f,%.9f,%.9f',v.x,v.y,v.z)or '-'end
local function log(self,event,detail)
 vans.log(string.format('[ReferenceAim302] event=%s update=%d consumed=%d sumX=%.9f sumY=%.9f status=%s %s',event,self.frame or 0,
  self.referenceConsumed or 0,self.referenceSumX or 0,self.referenceSumY or 0,tostring(self.referenceStatus),detail or ''))
end
local function view(self,event)
 local p=state.pistol;local camera=p and p.aimCamera;local o=p and p.get_object and p:get_object()
 if not valid(o)or not camera then log(self,event,'resolved=false');return end
 local f,ok=camera:get_resolved_view_forward();local c,pk=camera:get_resolved_view_position()
 local target=ok and pk and{x=c.x+100*f.x,y=c.y+100*f.y,z=c.z+100*f.z}or nil
 log(self,event,string.format('resolved=%s C=%s F=%s TDerived100=%s targetIsParameterReadback=false phase=%s p=%.6f g=%.6f aim=%.6f',
  tostring(ok and pk),fmt(c),fmt(f),fmt(target),p.phase or '-',p.torchWeight or -1,p.torchGripWeight or -1,p.torchAimWeight or -1))
end
local function ready(self)
 local p=state.pistol;local o=p and p.get_object and p:get_object()
 if not valid(o)or self.case~='final_hold'or self.failed or not runtime.is_gameplay_mode()then return false end
 local character=_G.__demohall_character_state or {}
 if p.characterName~=character.activeName or character.fullBodyActionActive or character.upperBodyAttackActive
  or state.weaponBusy or state.quickTurnActive or interactions.is_busy()or context.is_busy()or context.is_pose_restoring()or slice.contact~=nil then return false end
 if p.phase~='Aiming'or not p.aimHeld or not state.holding or not state.equipped or p.weaponKey~='AimLoop'
  or not p.actions or not p.actions.aim or not p.actions.equipped or not p.inputReady
  or not p.flashlightOn or(p.torchWeight or 0)<.9999 or(p.torchGripWeight or 0)<.9999 or(p.torchAimWeight or 0)<.9999
  or not p.torchAimReady or not p.torchAimTargetValid then return false end
 local n=p.nativeLayers or {};if n.shotActive or n.shotReturning then return false end
 if not valid(p.flashlightObject)or not valid(p.flashlightVisualObject)or not p.aimCamera then return false end
 local light=p.flashlightObject:get_spot_light_comp();local renderer=p.flashlightVisualObject:get_render_comp()
 if not light or not renderer or not renderer:is_enabled()or light:get_intensity()<=0
  or math.abs(light:get_intensity()-(p.flashlightIntensity or 5))>.01 then return false end
 if p.aimCamera:is_user_look_suppressed()then return false end
 local f,ok=p.aimCamera:get_resolved_view_forward();local c,pk=p.aimCamera:get_resolved_view_position()
 return ok and pk and f and c and finite(f.x)and finite(f.y)and finite(f.z)and finite(c.x)and finite(c.y)and finite(c.z)
  and f.x*f.x+f.y*f.y+f.z*f.z>1e-8
end
local function fail(self,reason)
 if self.referenceStatus=='failed'then return end
 self.referencePending=nil;self.referenceStatus='failed';log(self,'FAIL',reason)
 self:fail('ReferenceAim302 '..reason)
end
local function consume(self,mask)
 if self.referenceReleased or self.referenceMask~=mask or self.mask~=mask or vans.input~=mask then return 0,0 end
 local q=self.referencePending;if not q or self.referenceAimEnabled==false then return 0,0 end
 local age=vans.time_seconds()-q.clock
 if not finite(age)or age<0 or age>(self.referenceMouseLeaseSeconds or .1)then fail(self,'mouse lease expired before camera consumption');return 0,0 end
 if q.frame~=self.frame or not ready(self)then fail(self,'readiness changed before mouse consumption');return 0,0 end
 self.referencePending=nil;self.referenceConsumed=self.referenceConsumed+1
 self.referenceSumX=self.referenceSumX+q.dx;self.referenceSumY=self.referenceSumY+q.dy;self.referenceNeedView=true
 log(self,'MOUSE_CONSUMED',string.format('sample=%d/12 dx=%.9f dy=%.9f age=%.6f actualGetMouseDeltaCall=true',self.referenceConsumed,q.dx,q.dy,age))
 if self.referenceConsumed==12 then self.referenceStatus='settling';self.referenceSettleTime=0 end
 return q.dx,q.dy
end
local function install(self)
 if self.mask then return end
 for key,field in pairs(D.__fields)do if self[key]==nil and field.default~=nil then self[key]=field.default end end
 assert(self.poseOnly==true and self.referenceMouseSamples==12,'302 requires poseOnly=true and exactly12 samples')
 assert(finite(self.referenceMouseTotalX)and finite(self.referenceMouseTotalY),'302 mouse totals must be finite')
 local mt=getmetatable(assert(vans.input));assert(not(mt and mt.__index),'302 refuses an existing QA input shim; disable the other input owner')
 self.referenceReleased=false;self.referenceConsumed=0;self.referenceSumX=0;self.referenceSumY=0
 self.referencePending=nil;self.referenceReadyTime=0;self.referenceSettleTime=0;self.referenceNeedView=false;self.referenceNextAudit=0
 self.referenceStatus='waiting'
 start(self)
 local mask=assert(self.mask);assert(vans.input==mask,'175 input owner was not installed')
 self.referenceMask=mask;mask.get_mouse_delta=function()return consume(self,mask)end
 log(self,'INSTALLED',string.format('same175InputMask=true samples=12 totalX=%.9f totalY=%.9f readySeconds=%.3f enabled=%s updateIsNotAcceptedFrame=true',
  self.referenceMouseTotalX,self.referenceMouseTotalY,self.referenceReadySeconds,tostring(self.referenceAimEnabled~=false)))
end
D.on_start=install;D.on_enable=install
function D:on_update(dt)
 if self.referenceReleased then return end
 update(self,dt)
 if self.referenceNeedView then self.referenceNeedView=false;view(self,'AFTER_CONSUMED')end
 if vans.input~=self.mask then fail(self,'lost sole input owner');return end
 if self.failed then self.referencePending=nil;self.referenceStatus='failed';return end
 if self.referenceAimEnabled==false then
  self.referencePending=nil;self.referenceReadyTime=0
  if self.referenceConsumed>0 and self.referenceStatus~='done'then fail(self,'reference switch disabled during turn')end
  return
 end
 if self.referencePending then fail(self,'camera did not consume previous offered delta');return end
 if self.referenceStatus=='failed'then return end
 if self.referenceStatus=='done'then
  if vans.time_seconds()>=self.referenceNextAudit then self.referenceNextAudit=vans.time_seconds()+(self.referenceAuditSeconds or 1);view(self,'HELD_VIEW')end
  return
 end
 local r=ready(self);local normal=finite(dt)and dt>=0 and dt<=.1
 if self.referenceStatus=='waiting'then
  self.referenceReadyTime=r and normal and self.referenceReadyTime+dt or 0
  if self.referenceReadyTime<(self.referenceReadySeconds or .35)then return end
  self.referenceStatus='moving';view(self,'TURN_BEGIN')
 elseif not r then fail(self,'Aiming/full torch readiness lost during reference turn');return end
 if self.referenceStatus=='settling'then
  self.referenceSettleTime=normal and self.referenceSettleTime+dt or 0
  if self.referenceSettleTime>=(self.referenceSettleSeconds or .35)then
   self.referenceStatus='done';view(self,'TURN_DONE');self.referenceNextAudit=vans.time_seconds()+(self.referenceAuditSeconds or 1)
  end
  return
 end
 if not normal then fail(self,'long update interrupted the12-sample turn');return end
 local count=self.referenceConsumed+1
 local dx=self.referenceMouseTotalX/12;local dy=self.referenceMouseTotalY/12
 -- 最后一笔补齐浮点余量；-1.677为显示舍入，精确总Y仍是-20.119。
 if count==12 then dx=self.referenceMouseTotalX-self.referenceSumX;dy=self.referenceMouseTotalY-self.referenceSumY end
 self.referencePending={frame=self.frame,clock=vans.time_seconds(),dx=dx,dy=dy}
 log(self,'MOUSE_OFFER',string.format('sample=%d/12 dx=%.9f dy=%.9f notCountedUntilRead=true',count,dx,dy))
end
local function release(self)
 if self.referenceReleased then return end
 self.referenceReleased=true;self.referencePending=nil;self.referenceNeedView=false;self.referenceMask=nil
 local owned=vans.input==self.mask;local native=self.native
 disable(self);log(self,'RELEASE','inputWasOwned='..tostring(owned)..' restoredNativeInput='..tostring(owned and vans.input==native)..' preservedForeignOwner='..tostring(not owned)..' noNativeActorCommand=true')
end
D.on_disable=release;D.on_destroy=release
return mod
