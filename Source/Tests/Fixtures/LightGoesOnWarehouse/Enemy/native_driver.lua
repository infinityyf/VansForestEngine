-- 原生专项：只请求真实动作/原控制器输入，不伪造 Combat.Hit，不在运行中传送。
local S=require('slice_state')
local runtime=require('demohall_runtime')
local profile=require('slice_lighting_profile')
local D={__fields={scenario={type='string',default='normal'},runtimeSource={type='string',default=''},ownershipFixture={type='string',default=''}}}
local function object(n)return assert(vans.find_object(n),n)end
local function pos(o)return o:get_transform():get_position()end
function D:on_start()
 assert(loadfile(self.ownershipFixture))()(assert(loadfile(self.runtimeSource))())
 vans.log('[EnemyRuntimeOwnership] PASS isolated mixed-owner release/mode/reset contract')
 self.t=0;self.frame=0;self.stage='warmup';self.lookActive=true;self.native=vans.input;self.enemy=object('U01_FiberHost_TownJacket');self.player=object('SurvivalCharacter')
 self.controller=require('palm_performance').get_active
 self.hitCount=0;self.shotCount=0
 self.subs={vans.action.subscribe_action_event(self.enemy:get_guid(),'Combat.Hit',function(_,event)
  self.hitCount=self.hitCount+1;vans.log('[EnemyNativeReceipt] hit='..self.hitCount..' hand='..tostring(S.attackHand)..' time='..tostring(S.attackTime)..' phase='..S.phase)
 end),vans.action.subscribe_action_event(self.player:get_guid(),'Combat.Shot',function(_,event)
  self.shotCount=self.shotCount+1
  local p=event and event.payload or {};local i=p.surfaceImpact or {};local c=self.controller()
  local enemyImpact=c and (i.componentGuid==c.enemyPhysicsGuid or i.componentGuid==c.enemyControllerGuid)
  vans.log('[EnemyNativeReceipt] real_shot='..self.shotCount..' phase='..S.phase..' surfaceKind='..tostring(i.kind)..' component='..tostring(i.componentGuid)..' region='..tostring(i.region)..' enemyImpact='..tostring(enemyImpact)..' shot='..tostring(p.shot and p.shot.id))
 end)}
 local driver=self
 vans.input=setmetatable({is_key_down=function(k)
  if driver.walkKeys then return driver.walkKeys[k] or false end
  return driver.move and k=='S'or driver.strafe and k=='A'or driver.forward and k=='W' end,
  is_key_pressed=function(k)return k=='LEFT_CONTROL'and driver.ctrl or k=='F'and driver.activate or k=='H'and driver.equip end,
  is_mouse_button_down=function(k)return k=='RIGHT'and (driver.aim or driver.lookActive)end,
  is_mouse_button_pressed=function(k)return k=='LEFT'and driver.fire end,
  get_mouse_delta=function()if driver.forward then return 0,0 end;return driver.lookDX or 0,driver.lookDY or 0 end},{__index=self.native})
 -- 战斗验收保持原生 TPS Follow/aim，不播放观察 Timeline CameraCut。
 vans.log('[EnemyNative] fixture_started scenario='..self.scenario..'; no_runtime_teleport no_hit_injection')
end
function D:light()
 for name,settings in pairs(profile.lights)do
  if name:find('U01',1,true)or name:find('Storage',1,true)then
   local o=vans.find_object(name)
   if o then local c=o:get_spot_light_comp()or o:get_point_light_comp();if c then c:set_intensity(settings[2])end end
  end
 end
end
function D:on_update(dt)
 self.frame=self.frame+1;self.t=self.t+dt;self.activate=false;self.equip=false;self.fire=false
 -- 从正式初始站位用实际角色输入迈到通道中，避免肩侧贴架；不改变相机/环境。
 self.strafe=self.scenario~='disable' and self.scenario~='original' and self.scenario~='crouch' and self.scenario~='east' and self.scenario~='west' and self.scenario~='unreachable' and self.t>.35 and self.t<.52
 self.forward=self.t>5.8 and (self.scenario=='turn90'and self.t<6.8 or self.scenario=='turn180'and self.t<7.6)
 if self.scenario=='flank' then
  self.strafe=false
  self.walkKeys={W=self.t>6 and pos(self.player).x<33.57}
 end
 self:light();local c=self.controller()
 if not c then
  if self.frame==30 then error('EnemyNative controller instance bridge unavailable')end
  return
 end
 do
  -- 只通过原 Follow 的正常看向输入；不另写相机，不改玩家控制器/瞄准参考。
  local camera=object('MainCamera'):get_camera_comp();local p=camera:get_resolved_view_position();local f=camera:get_resolved_view_forward();local e=pos(self.enemy)
  local x,y,z=e.x-p.x,e.y+1.12-p.y,e.z-p.z
  if self.scenario=='burst_right' then z=z-.14 end
  local wantedYaw=math.deg(math.atan(z,x));local actualYaw=math.deg(math.atan(f.z,f.x))
  local wantedPitch=math.deg(math.atan(y,math.sqrt(x*x+z*z)));local actualPitch=math.deg(math.asin(math.max(-1,math.min(1,f.y))))
  local delta=(wantedYaw-actualYaw+180)%360-180
  self.lookDX=math.max(-6,math.min(6,delta/.12));self.lookDY=math.max(-6,math.min(6,(actualPitch-wantedPitch)/.12))
 end
 if self.scenario=='crouch' then
  c:request_settle(self.t<12);self.ctrl=false
  local step=self.t>=10 and 3 or self.t>=7 and 2 or self.t>=2 and 1 or 0
  if step>0 and step~=self.ctrlStep then self.ctrl=true;self.ctrlStep=step end
  if self.frame%20==0 then
   local cap=self.player:get_cct_comp():get_capsule_state()
   vans.log(string.format('[EnemyCrouch] t=%.3f crouch=%s half=%.3f head=%.3f chest=%.3f seen=%s',self.t,tostring(cap.crouched),cap.half_height,pos(object('Survival_Head_HurtBody')).y,pos(object('Survival_Chest_HurtBody')).y,tostring(c.sense.visible)))
  end
 end
 if self.scenario=='disable' then
  local cap=self.player:get_cct_comp()
  if self.t>6.25 and not self.disabled then
   self.disabled=true;cap:set_enabled(false);vans.log('[EnemyDisable] off='..tostring(not cap:is_enabled()))
  elseif self.t>9.5 and not self.restored then
   self.restored=true
   assert(c.path==nil and c.sense.last==nil and not c:is_engaged(c.flowEpoch) and S.locomotionIntent.settle)
   cap:set_enabled(true);vans.log('[EnemyDisable] cleared memory/path/engagement, restored='..tostring(cap:is_enabled()))
  end
 end
 if self.t>1.05 and not self.started then
  self.started=true
  if (self.scenario:find('interrupt',1,true) or self.scenario:find('burst',1,true))then self.equip=true;self.aim=true end
 end
 if self.t>1.6 and not self.requested then
  self.requested=true
  c:set_autonomous(true);c:set_attack_allowed(true);self.activate=true

 end
 if self.scenario=='brake' and self.requested then
  local m=S.locomotion
  if not self.brakeAt and m and m.state=='PalmWalk' and m.time>.30 then
   self.brakeAt=self.t;c:set_attack_allowed(false);c:request_settle(true)
   vans.log('[EnemyNative] brake requested mid-stride t='..self.t)
  elseif self.brakeAt and not self.stoppedAt and c:is_safe_for_cinematic() then
   self.stoppedAt=self.t;vans.log('[EnemyNative] supported stop safe t='..self.t)
  elseif self.stoppedAt and not self.resumed and self.t>self.stoppedAt+.65 then
   self.resumed=true;c:request_settle(false);c:set_attack_allowed(true)
   vans.log('[EnemyNative] resumed after support t='..self.t)
  end
 end
 if self.scenario=='cross' and self.requested then
  -- Same opening as the stationary case. Cross the lane as the stop plants.
  c:set_attack_allowed(self.t>=9.58)
  self.walkKeys={D=self.t>=9.43 and self.t<9.74}
 end
 if self.scenario=='path_reset' then
  self.walkKeys={}
  if not self.oldGeneration and c.path and c.path.query then
   self.oldGeneration=S.reset;self.resetAt=self.t
   c:reset_for_retry(71,false)
   assert(not c:is_engaged(71) and not c:is_engaged(70))
  elseif self.oldGeneration and not self.resetChecked and self.t>self.resetAt+.15 then
   assert(S.reset~=self.oldGeneration and not c.path and not c.sense.last and S.locomotionIntent.settle)
   self.resetChecked=true;vans.log('[EnemyNative] reset during owned path, stale intent retired before reactivation')
  end
 end
 if S.phase=='attack' then
  self.sawAttack=true
  if S.attackTime>.35 and not self.bodyProbe then
   self.bodyProbe=true
   local e=pos(self.enemy)
   for _,probe in ipairs({{name='current',x=e.x,z=e.z},{name='initial',x=36.62,z=-10.18}})do
    for _,controllers in ipairs({false,true})do
     local hit=vans.physics_query.raycast({origin={x=probe.x,y=1.1,z=probe.z-1},direction={x=0,y=0,z=1},distance=2,include_static=false,include_dynamic=true,include_triggers=true,include_controllers=controllers,ignored_transform_id=self.player:get_transform_id()})
     vans.log('[EnemyBodyProbe] at='..probe.name..' controllers='..tostring(controllers)..' object='..tostring(hit and hit.object_name)..' region='..tostring(hit and hit.hit_region)..' distance='..tostring(hit and hit.distance))
    end
   end
  end
  if self.scenario=='miss'and S.attackTime>.65 and S.attackTime<1.65 then self.move=true else self.move=false end
  if self.scenario=='release_range'and S.contact and S.attackTime>2.31 then self.move=true end
  local interrupt=self.scenario=='interrupt_early' and (self.shotCount==0 and .65 or 1.083) or self.scenario=='interrupt_late'and 1.083 or nil
  if interrupt and S.attackTime>=interrupt and not self.shotRequested then self.shotRequested=true;self.fire=true;vans.log('[EnemyNativeInput] fire requested phase='..tostring(S.attackTime))end
  if (self.scenario=='safe_gate'or self.scenario=='reset'and self.reactivated)and S.attackTime>.65 and not self.gated then
   self.gated=true;c:request('r');c:set_attack_allowed(false);c:request_settle(true)
   assert(c.pending==nil,'Closed next-attack gate retained queued request')
   vans.log('[EnemyNative] next_attack_gate_closed current='..tostring(S.attackTime)..' cleared_pending=true')
  end
  if self.scenario=='reset'and S.contact and not self.resetRequested then
   self.resetRequested=true;self.resetAt=self.t
   local h=S.attackHandle;local oldHand=S.attackHand
   c:reset(false)
   local remaining=vans.action.query_actions(self.enemy:get_guid(),'Gameplay.LightGoesOn.HandAttack_'..oldHand)
   vans.log('[EnemyNative] reset_without_teleport oldHandle='..tostring(h and h.index)..'/'..tostring(h and h.generation)..' oldActiveCount='..tostring(remaining and #remaining or 0)..' generation='..tostring(S.reset)..' characterRestricted='..tostring(runtime.character_restricted()))
  end
 elseif self.sawAttack and S.phase=='hunt' and not self.second and self.scenario=='normal'then
  self.second=true;vans.log('[EnemyNative] autonomous followup')
 end
 if S.phase~='attack'then self.move=false;if self.shotCount==1 then self.shotRequested=false end end
 if self.resetAt and self.t>self.resetAt+.7 and not self.reactivated then
  self.reactivated=true;self.activate=true;c:set_attack_allowed(true);vans.log('[EnemyNative] post_reset_reveal')
 end
 if self.scenario:find('burst',1,true) and self.t>6.5 and self.t<12 and self.t>=(self.nextFire or 0)then
  self.fire=true;self.nextFire=self.t+.43
 end
 if (self.scenario=='cover' or self.scenario=='east' or self.scenario=='west') and self.t>1 and not self.probes then
  self.probes={}
  for _,pair in ipairs({{35,-11,35,-8},{31,-11,31,-8},{35,-11,35,-18}})do
   local q,err=vans.navigation.request_path({x=pair[1],y=0,z=pair[2]},{x=pair[3],y=0,z=pair[4]},{map_id='World',profile_id='Humanoid',goal_acceptance='projected',goal_projection_tolerance=.5,nearest_extents={x=.55,y=.85,z=.55}})
   vans.log('[EnemyNavProbe] submitted='..tostring(q~=nil)..' error='..tostring(err))
   if q then self.probes[q]=table.concat(pair,',')end
  end
 end
 for q,label in pairs(self.probes or {})do
  local result=vans.navigation.get_query_state(q)
  if result and result.state=='finished'then
   local points={}
   for _,v in ipairs(result.points)do points[#points+1]=string.format('%.2f,%.2f',v.x,v.z)end
   vans.log('[EnemyNavProbe] '..label..' '..result.topology..' '..result.failure..' '..table.concat(points,' / '))
   vans.navigation.release_query(q);self.probes[q]=nil
  end
 end
 if self.scenario=='cover' and self.t>6 then
  -- Walk around the actual eastern shelf end using ordinary view-relative WASD.
  -- The enemy receives no route, transform, target or hit from this driver.
  local route={{36.95,-12.0},{37.46,-10.3},{37.38,-8.0},{34.55,-7.95},{37.40,-8.0},{37.46,-10.6},{35.8,-11.85}}
  self.way=self.way or 1;local g=route[self.way];self.walkKeys={}
  c:set_attack_allowed(self.way>=6)
  if g and self.t>=(self.waitUntil or 0)then
   local p=pos(self.player);local dx,dz=g[1]-p.x,g[2]-p.z;local d=math.sqrt(dx*dx+dz*dz)
   if d<.38 then
    vans.log('[EnemyRoute] reached='..self.way..' t='..self.t)
    if self.way==4 then self.waitUntil=self.t+3.5 end
    self.way=self.way+1
   else
    local v=object('MainCamera'):get_camera_comp():get_resolved_view_forward()
    local angle=(math.deg(math.atan(dz,dx)-math.atan(v.z,v.x))+180)%360-180
    self.lookDX=math.max(-10,math.min(10,angle/.12))
    self.lookDY=math.max(-5,math.min(5,(math.deg(math.asin(v.y))+8)/.12))
    local forward=(dx*v.x+dz*v.z)/d;local right=(dz*v.x-dx*v.z)/d
    self.walkKeys={W=forward>.37,S=forward<-.37,D=right>.37,A=right<-.37}
   end
  end
 end
 if c.braceAt and S.time-c.braceAt<.36 and self.frame%2==0 then
  local slot=self.enemy:get_anim_comp():get_slot_status(c.braceSlot)
  local e=pos(self.enemy);local l=pos(object('HC_l_1_Whole'));local r=pos(object('HC_r_1_Whole'))
  vans.log(string.format('[EnemyBrace] t=%.4f handle=%s clip=%s state=%s time=%.4f weight=%.4f relativeL=%.4f,%.4f,%.4f relativeR=%.4f,%.4f,%.4f',
   self.t,tostring(c.braceSlot),slot.clipName,slot.state,slot.playbackTime,slot.weight,l.x-e.x,l.y-e.y,l.z-e.z,r.x-e.x,r.y-e.y,r.z-e.z))
 end
 if self.frame%6==0 then
  local p,e=pos(self.player),pos(self.enemy);local m=S.locomotion or {};local f=S.fiberStatus or {};local safe,reason=c:is_safe_for_cinematic()
  local r=f.r or {};local l=f.l or {}
  vans.log(string.format('[EnemyNativeFrame] f=%d dt=%.5f t=%.4f phase=%s hand=%s actionT=%.4f contact=%s motion=%s motionT=%.4f motionEvents=%s grounded=%s blocked=%s yaw=%.3f enemy=%.4f,%.4f,%.4f player=%.4f,%.4f,%.4f wrapL=%.4f errR=%.4f safe=%s/%s cameraAllowed=%s hits=%d shots=%d',
   self.frame,dt,self.t,S.phase,tostring(S.attackHand),S.attackTime or 0,tostring(S.contact),m.state or 'none',m.time or 0,tostring(m.movementEvents),tostring(m.grounded),tostring(m.blocked),S.yaw or 0,e.x,e.y,e.z,p.x,p.y,p.z,l.wrapWeight or 0,r.guideErrorM or 0,tostring(safe),reason,tostring(runtime.can_control_camera()),self.hitCount,self.shotCount)..' characterAllowed='..tostring(runtime.can_control_character())..' restricted='..tostring(runtime.character_restricted())..' pending='..tostring(c.pending)..' settle='..tostring(c.settleRequested)..' horizontalDistance='..tostring(math.sqrt((p.x-e.x)^2+(p.z-e.z)^2))..' cancelReason='..tostring(S.cancelReason)..' engaged='..tostring(c:is_engaged(c.flowEpoch))..' sense='..tostring(c.sense.state))
 end
 if self.frame==60 or self.frame%600==0 then
  local camera=object('MainCamera'):get_camera_comp();local cp,ok=camera:get_resolved_view_position();local cf=camera:get_resolved_view_forward()
  vans.log(string.format('[EnemyNativeCamera] frame=%d position=%.5f,%.5f,%.5f forward=%.5f,%.5f,%.5f resolved=%s',self.frame,cp.x,cp.y,cp.z,cf.x,cf.y,cf.z,tostring(ok)))
 end
 if S.phase=='attack'and self.frame%12==0 then
  local hand=S.attackHand;local root=object('HC_'..hand..'_1_Whole'):get_transform();local p=root:get_position()
  local expected=root:transform_point({x=0,y=0,z=.12});local q=pos(object('HC_Aim_'..hand..'_1'))
  local error=math.sqrt((expected.x-q.x)^2+(expected.y-q.y)^2+(expected.z-q.z)^2)
  vans.log(string.format('[EnemyNativePalm] scriptUpdate=%d poseSample=completedPriorRenderPrep hand=%s actionT=%.5f phase=%s socketRoot=%.6f,%.6f,%.6f aim1=%.6f,%.6f,%.6f nativeRootTangentErrorM=%.8f',self.frame,hand,S.attackTime,S.attackPhase or '',p.x,p.y,p.z,q.x,q.y,q.z,error))
 end
end
function D:on_disable()
 if self.disabled and not self.restored and self.player:is_valid() then self.player:get_cct_comp():set_enabled(true) end
 vans.input=self.native
 for _,id in ipairs(self.subs or{})do vans.action.unsubscribe_action_event(id)end
 vans.log('[EnemyNative] fixture_closed hits='..self.hitCount..' shots='..self.shotCount..' characterRestricted='..tostring(runtime.character_restricted()))
end
D.on_destroy=D.on_disable
return {Driver=D}
