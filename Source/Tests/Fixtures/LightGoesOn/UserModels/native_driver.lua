-- First stage4 native route: controlled original input facade; video/receipts require independent review.
-- Baseline spawn unchanged. No actor/CCT position writes, enemy requests, fabricated contact or hit.
local S=require('slice_state')
local control=require('demohall_runtime')
local interaction=require('leon_interaction_state')
local weapon=require('leon_survival_state')
local D={__fields={switchCase={type='string',default='ordinary'},gatePath={type='string',default=''},abortPath={type='string',default=''}}}
local function exists(path)if path==''then return false end;local f=io.open(path,'rb');if f then f:close();return true end;return false end
local function clamp(x,a,b)return math.max(a,math.min(b,x))end
local function angle(x)return(x+180)%360-180 end
local function position(o)return o:get_transform():get_position()end
function D:log(text)vans.log('[WarehouseSequenceRoute] '..text)end
-- Positive controls on the same Player-layer query before transfer and after X.
function D:probe_body(label,expected)
 local e=self.enemy;local p=position(e);local id=e:get_transform_id()
 local pass=true
 for _,h in ipairs({.48,1.23})do
  local own,clear=false,false
  for _,a in ipairs({{1,0},{-1,0},{0,1},{0,-1}})do
   local hit=vans.physics_query.sweep_sphere({origin={x=p.x-a[1]*.52,y=p.y+h,z=p.z-a[2]*.52},
    direction={x=a[1],y=0,z=a[2]},distance=1.04,radius=.025,collision_layer='Player',
    ignored_transform_id=0xffffffff,include_static=true,include_dynamic=true,include_controllers=true,include_triggers=false})
   own=own or (hit and (hit.transform_id==id or hit.object_guid==e:get_guid())) or false
   clear=clear or not hit
   self:log(string.format('bodyQuery %s center=%.4f,%.4f,%.4f axis=%d,%d target=%s/%s hit=%s/%s name=%s distance=%s',
    label,p.x,p.y+h,p.z,a[1],a[2],tostring(e:get_guid()),tostring(id),tostring(hit and hit.object_guid),
    tostring(hit and hit.transform_id),tostring(hit and hit.object_name),tostring(hit and hit.distance)))
  end
  if own~=expected or (not expected and not clear)then pass=false end
 end
 self:log('bodyQuery '..label..' pass='..tostring(pass))
 return pass
end
function D:on_start()

 if self.switchCase=='lifecycle'then
  local path=self.gatePath..'.cycle';local f=io.open(path,'rb');local number=f and tonumber(f:read('*a'))or 0;if f then f:close()end
  number=number+1;f=assert(io.open(path,'wb'));f:write(tostring(number));f:close()
  self.switchCase=({'empty','cancel_guard','asset_story'})[number]or'asset_story';self:log('ASSET_CYCLE '..number..' case='..self.switchCase)
 end
 self.native=vans.input;self.time=0;self.stage='entry';self.down={};self.attacks={};self.attempts=0;self.receipts={}
 local driver=self
 self.proxy=setmetatable({is_key_down=function(k)return driver.down[k]==true end,
  is_key_pressed=function(k)
   if k=='R'and driver.key==k and driver.switchCase=='death_fatal'then
    driver:log('presentation edge read equipped='..tostring(weapon.equipped)..' busy='..tostring(weapon.weaponBusy)..' phase='..tostring(weapon.pistol.phase))
   end
   return driver.key==k
  end,is_key_released=function()return false end,
  is_mouse_button_down=function(k)return k=='RIGHT'and driver.aim==true end,
  is_mouse_button_pressed=function(k)return k=='LEFT'and driver.fire==true end,
  is_mouse_button_released=function()return false end,
  get_mouse_delta=function()return driver.dx or 0,driver.dy or 0 end},{__index=self.native})
 vans.input=self.proxy
 -- Observe the actual submission result inside the original owner call.
 if self.switchCase=='death_fatal'then
  self.activate=vans.action.try_activate
  self.monitor=function(owner,id,...)
   local result,why=driver.activate(owner,id,...)
   if tostring(id):match('Reload$')then driver:log('presentation admission='..tostring(result and result.success)..' reason='..tostring(why or result and result.message))end
   return result,why
  end
  vans.action.try_activate=self.monitor
 end
 self.submit=vans.postprocess.update_override
 self.pass=function(token,profile)
  local ok,why=driver.submit(token,profile)
  if ok then
   local v=profile.vignette.intensity;local b=profile.bloom.intensity
   if not driver.lastV or math.abs(v-driver.lastV)>.004 or math.abs(b-driver.lastB)>.035 then
    driver.lastV=v;driver.lastB=b
    driver:log('accepted PP t='..driver.time..' vignette='..v..' bloom='..b..' blur='..tostring(profile.motionBlur.enable)..' dof='..tostring(profile.dof.enable))
   end
  end
  return ok,why
 end
 vans.postprocess.update_override=self.pass
 self.player=assert(vans.find_object('SurvivalCharacter'));self.camera=assert(vans.find_object('MainCamera'))
 self.enemy=assert(vans.find_object('U01_FiberHost_TownJacket'))
 local panel=vans.find_object('WH_ServiceDoor/Mat_WH_Dark_Painted_Steel')
 if panel then self:log('service door panel transform='..panel:get_transform_id()..' guid='..panel:get_guid())end
 self.subs={vans.action.subscribe_action_event(self.player:get_guid(),'Combat.Shot',function(_,ev)local i=ev and ev.payload and ev.payload.surfaceImpact;self.actualShots=(self.actualShots or 0)+1;self:log('actual Combat.Shot kind='..tostring(i and i.kind)..' target='..tostring(i and i.componentGuid))end),
  vans.action.subscribe_action_event(self.enemy:get_guid(),'Combat.Hit',function()self:log('actual Combat.Hit; source pipeline unchanged')end)}
 self:log('START original baseline spawn; native continuous video and actual receipts required for acceptance')
end
function D:look(target)
 self.aim=true -- captureMouse=false: real RMB observation, never bypass the original look guard.
 local c=self.camera:get_camera_comp():get_camera_control_snapshot()
 if not c or not c.completed then return end
 local p,f=c.resolved.position,c.resolved.forward
 local x,y,z=target.x-p.x,target.y-p.y,target.z-p.z
 local rate=self.hitAttempt and 56 or 24
 self.dx=clamp(angle(math.deg(math.atan(z,x))-math.deg(math.atan(f.z,f.x)))/.12,-rate,rate)
 self.dy=clamp(-(math.deg(math.atan(y,math.sqrt(x*x+z*z)))-math.deg(math.asin(clamp(f.y,-1,1))))/.12,-12,12)
end
function D:walk(goal,slow,tolerance)
 local c=self.camera:get_camera_comp():get_camera_control_snapshot();if not c or not c.completed then return false end
 local p=position(self.player);local x,z=goal.x-p.x,goal.z-p.z;local n=math.sqrt(x*x+z*z)
 if n<(tolerance or .13)then return true end
 local f=c.gameplay.forward;local l=math.sqrt(f.x*f.x+f.z*f.z);if l<.1 then return false end
 local forward=(x*f.x+z*f.z)/(n*l);local right=(-x*f.z+z*f.x)/(n*l)
 if forward>.34 then self.down.W=true elseif forward<-.34 then self.down.S=true end
 if right>.34 then self.down.D=true elseif right<-.34 then self.down.A=true end
 if slow~=false then self.down.LEFT_ALT=true end;return false
end
local function recovering()
 return S.phase=='release_tail'or(S.phase=='attack'and(S.attackPhase=='recover'or S.attackPhase=='exit'))
end
function D:observe_switch(r)
 local f=r.flow;local session=interaction.session;local w=session and session.warehouse
 local prop=weapon.pistol
 if prop then
  local key=table.concat({tostring(prop.phase),tostring(prop.flashlightOn),tostring(prop.torchVisualEnabled),tostring(prop.warehouseContact~=nil)},'/')
  if key~=self.propState then self.propState=key;self:log('carry t='..self.time..' phase/light/visible/contact='..key)end
  if self.lightBefore and f.state=='Complete' and not prop.torchVisualEnabled then self.failed=true;self:log('FAIL carried lamp disappeared');return end
  if w and w.acquired then
   if self.lightBefore==nil then self.lightBefore=prop.flashlightOn==true end
   if (prop.flashlightOn==true)~=self.lightBefore then self.failed=true;self:log('FAIL light changed during session');return end
  end
 end
 local function once(name,condition,detail)
  if condition and not self.receipts[name]then
   self.receipts[name]=true
   self:log('switch_receipt '..name..' t='..self.time..' revision='..tostring(session and session.revision or self.revision)
    ..' phase='..tostring(S.phase)..' cameraOwned='..tostring(r.cinema.controlAcquired==true)..' '..(detail or''))
  end
 end
 once('waiting',f.switchIntent~=nil)
 if w and w.acquired then
  if self.revision and self.revision~=session.revision then self.failed=true;self:log('FAIL multiple sessions for one F');return end
  self.revision=session.revision
  once('acquired',true,'armed='..tostring(w.armed))
  once('approachTPS',not f.contactHandle and not r.cinema.controlAcquired)
  once('E1',f.contactHandle and f.contactHandle.segment=='ContactHold'and r.cinema.controlAcquired)
  once('guard',f.guardOpened)
  once('touch',f.touch~=nil and not f.committed)
  once('bottom',session.subject.leverAtBottom and session.committed and f.committed)
  once('lever',f.response and f.response.revision==session.revision and session.committed,
   'readAngle='..tostring(f.response and f.response.angle))
 end
 local h,k,d=f.contactHandle,f.response,r.enemy.disassembly
 once('Box',h and h.shot=='Box' and h.tracking and h.seen>.10 and d and d.leadResponding)
 once('E2',h and h.shot=='E2' and h.tracking and r.cinema.controlAcquired)
 if k and d then
  if k.epoch~=d.epoch or k.revision~=d.revision or d.generation~=S.reset then
   self.failed=true;self:log('FAIL mixed device generation');return
  end
  for _,key in ipairs({'tension','coatSlip','silhouetteGone','wetSpread','firstTugSettled'})do
   once(key,d[key]~=nil,'sample='..tostring(d[key]))
  end
  local motor=self.enemy:get_cct_comp()
  local solid=self.enemy:get_physics_comp():is_enabled()or motor:is_enabled()or motor:is_collision_enabled()
  local body=self.enemy:get_render_comp():is_enabled()
  local coat=d.coat:get_render_comp():is_enabled()
  local threads=d.threads:get_render_comp():is_enabled()
  local function localPoint(o,name)
   local b=o:get_anim_comp():get_bone_world_position(name)
   return b and o:get_transform():inverse_transform_point(b)
  end
  local hood=localPoint(d.coat,'Pleat_150')
  local cuff=localPoint(d.coat,'Sleeve_l_031')
  local tip=localPoint(d.threads,'Draw6_008')
  local lead=localPoint(d.outlet,'Lead_003')
  local function xyz(v)return v and string.format('%.4f,%.4f,%.4f',v.x,v.y,v.z)or'missing'end
  local snap=self.camera:get_camera_comp():get_camera_control_snapshot()
  if not d.transferred and self.time>=(self.nextSupport or 0)then
   self.nextSupport=self.time+.05
   local anim=self.enemy:get_anim_comp()
   local l,rr=anim:get_bone_world_position('foot_l'),anim:get_bone_world_position('foot_r')
   self:log('support t='..self.time..' left='..xyz(l)..' right='..xyz(rr)..' root='..xyz(position(self.enemy)))
  end
  if self.time>=(self.nextStory or 0)or self.lastTransfer~=d.transferred then
   self.nextStory=self.time+.033;self.lastTransfer=d.transferred
   self:log(string.format('story t=%.4f frame=%s stage=%s shot=%s phase=%s sample=%s clip=%s body=%s coat=%s threads=%s solid=%s lead=%s hood=%s cuff=%s tip=%s',
    self.time,tostring(snap and snap.frame),k.stage,tostring(h and h.shot),S.phase,tostring(d.serial),tostring(S.inversionTime),
    tostring(body),tostring(coat),tostring(threads),tostring(solid),xyz(lead),xyz(hood),xyz(cuff),xyz(tip)))
  end
  if d.held and not d.transferred and hood and cuff and not coat then self.heldHood=hood;self.heldCuff=cuff end
  if d.transferred and not self.receipts.transfer then
   local function gap(a,b)return a and b and math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2)or math.huge end
   self:log('transfer hiddenToShown hoodGap='..gap(hood,self.heldHood)..' cuffGap='..gap(cuff,self.heldCuff))
  end
  if d.transferred and (body or solid or not coat or not threads or not hood or not tip)then
   self.failed=true;self:log('FAIL transfer visibility, pose or collision');return
  end
  once('transfer',d.transferred and self.heldHood~=nil)
  once('loop',d.looping and S.phase=='residue_alive')
 end
 once('poseReady',f.contactPoseReady)
 once('returnedTPS',f.state=='Complete'and not r.cinema.controlAcquired and not interaction.session)
 if self.lastF and not self.cancelSent and self.time-self.lastF>6 and not self.receipts.acquired then
  self.failed=true;self:log('FAIL single F not acquired; no retry')
 end
end
local function sameProfile(a,b)
 if type(a)~=type(b)then return false end
 if type(a)~='table'then return a==b end
 for k,v in pairs(a)do if not sameProfile(v,b[k])then return false end end
 for k in pairs(b)do if a[k]==nil then return false end end
 return true
end
function D:audit_profile(r)
 if r.profile.base then self.base=r.profile.base end
 if not self.base or self.checkedProfile or (r.flow.state~='Dead'and r.flow.state~='Complete')then return end
 local token,b=vans.postprocess.begin_override()
 if not token then return end
 local released=vans.postprocess.release_override(token)
 self.checkedProfile=released and sameProfile(self.base,b)
 self:log('profile_restored='..tostring(self.checkedProfile)..' released='..tostring(released))
 if not self.checkedProfile then self.failed=true;self:log('FAIL profile mismatch')end
end
function D:failure_route(r,dt)
 local flow=r.flow;local o=flow.observation or{}
 local a=interaction.actors[(_G.__demohall_character_state or{}).activeName]
 local cap=a and a.motor:get_capsule_state()
 if self.switchCase=='death_fatal'and self.finalInput and not self.activePresentation then
  local w=weapon.pistol;local h=w and w.actions and w.actions.reload
  if h and w.phase=='Reloading'then
   self.activePresentation=true;self:log('confirmed active presentation handle='..h.index..'/'..h.generation)
  end
 end
 if a and self.time>=(self.nextPose or 0)then
  self.nextPose=self.time+.04
  local anim=a.object:get_anim_comp()
  local hip,l,h=anim:get_bone_world_position('pelvis'),anim:get_bone_world_position('foot_l'),anim:get_bone_world_position('foot_r')
  local m=a.mover;local stop=m.warehouseEntryStop
  if hip and l and h then self:log(string.format('stance t=%.3f hp=%s low=%s hip=%.3f relative=%.3f base=%s clock=%.3f stop=%s wheel=%s busy=%s',self.time,tostring(o.health),tostring(cap.crouched),hip.y,hip.y-(l.y+h.y)*.5,tostring(m.base),m.clock,tostring(stop and stop.warehouse.approachStep),tostring(m.wheelActive),tostring(weapon.weaponBusy)))end
 end
 if o.health~=self.lastHealth then
  self.lastHealth=o.health
  self:log('health='..tostring(o.health)..' low='..tostring(cap and cap.crouched)..' enemy='..S.phase..' t='..self.time)
 end
 if flow.state=='Combat'and not self.retried then
  if self.switchCase=='death_fatal'then
   local w=weapon.pistol
   local active=vans.action.query_actions(self.player:get_guid(),'Gameplay.DemoHall.Player.Pistol.Equipped')or{}
   if #active~=self.lastCarryCount then self.lastCarryCount=#active;self:log('actual carry action count='..#active..' t='..self.time)end
   if w and w.phase=='Holstered'and not self.drawn and o.health and o.health<=72 and control.can_control_character()then self.key='H';self.drawn=true
   elseif o.health and o.health<=28 and w and w.phase=='Equipped'and not weapon.weaponBusy and control.can_control_character()and not self.finalInput then
    self.afterGrip=(self.afterGrip or 0)+dt
    if S.phase=='hunt'and not S.attackHandle then self.key='R';self.finalInput=true;self:log('late presentation after genuine low health')end
   end
  end
  if self.switchCase=='death_interrupt'then
   local w=weapon.pistol
   if w and w.phase=='Holstered'and not self.drawn then self.key='H';self.drawn=true
   elseif w and w.phase=='Equipped'and not weapon.weaponBusy and control.can_control_character()then
    if not self.normalPresentation then self.key='R';self.normalPresentation=true
    elseif S.phase=='attack'and self.lastTakeover~=S.epoch and S.attackTime>.18 then
     self.key='R';self.lastTakeover=S.epoch;self:log('original presentation input during '..S.attackHand)
    end
   end
  end
  if self.switchCase=='death_low'and o.health==44 and cap.crouched and control.can_control_character()then
   self.lowStep=(self.lowStep or 0)+dt
   if self.lowStep<.31 then self.down.A=true;self.down.LEFT_ALT=true end
  end
  if self.switchCase=='death_low'and not self.lowRequested and S.phase=='attack'then
   self.key='LEFT_CONTROL';self.lowRequested=true;self:log('original crouch edge')
  end
  -- Face away only through normal observation to check spatial warning outside view.
  if self.switchCase=='death_stand'and S.phase=='hunt'and (flow.playableSeconds or 0)>4 then
   local p=position(self.player);self:look({x=p.x-6,y=1.3,z=p.z})
  end
 elseif flow.state=='Dead'and not self.retried then
  local d=r.actor.defeat
  if d and d.held then
   self.held=(self.held or 0)+dt
   if self.held>.7 then
    if d.low~=(self.switchCase=='death_low')or not self.checkedProfile then self.failed=true;self:log('FAIL death stance or profile');return end
    self.key='X';self.retried=true;self:log('actual X after settled defeat')
   end
  end
 elseif self.retried and flow.state=='Dark'and o.health==100 and not cap.crouched and control.can_control_character()then
  local p=position(self.player)
  if not self.spawn then
   self.spawn=p;self:log('retry foot='..p.x..','..p.y..','..p.z..' health='..o.health)
   if math.abs(p.x-24.15)>.12 or math.abs(p.z+10.45)>.12 then self.failed=true;self:log('FAIL checkpoint foot');return end
  end
  self.down.W=true;self.aim=true;self.dx=1
  if p.x>self.spawn.x+.35 then self.done=true;self:log('SPECIAL_FINISHED death X fresh movement')end
 end
end
function D:cover(r,dt)
 if r.flow.state~='Combat'then return end
 local route={{31,-11.95},{36.95,-12},{37.46,-10.3},{37.38,-8},{34.55,-7.95},{37.4,-8},{37.46,-10.6},{35.8,-11.85}}
 self.way=self.way or 1
 local p=position(self.player);local goal=route[self.way]
 if not goal then self.done=true;self:log('SPECIAL_FINISHED east shelf out and back in live TPS');return end
 local x,z=goal[1]-p.x,goal[2]-p.z;local n=math.sqrt(x*x+z*z)
 local snap=self.camera:get_camera_comp():get_camera_control_snapshot()
 if snap and snap.completed then
  local f=snap.gameplay.forward
  self.aim=true;self.dx=clamp(angle(math.deg(math.atan(z,x))-math.deg(math.atan(f.z,f.x)))/.12,-10,10)
  self.dy=clamp((math.deg(math.asin(clamp(f.y,-1,1)))+8)/.12,-5,5)
 end
 if n<.36 then
  self:log('shelf waypoint '..self.way..' t='..self.time);self.way=self.way+1
 else self:walk({x=goal[1],z=goal[2]},false,.36)end
end
function D:boundary(r,dt)
 local f=r.flow;local o=f.observation;local p=position(self.player)
 if not o or f.state~='Combat'then return end
 self:look({x=33,y=1.35,z=-10.45})
 if not self.leaving then
  if S.phase=='attack'then self.leaving=true;self:log('withdraw during '..tostring(S.attackPhase))else return end
 end
 if not self.outside then
  self:walk(p.x>27.15 and{x=26.95,z=-10.45}or{x=24.35,z=-10.45},false)
  if not o.insideWarehouse then self.outside=f.combatSeconds;self.outTime=0 end
 elseif not self.reenter then
  self.outTime=self.outTime+dt
  if r.enemy.attackAllowed or not r.enemy.settleRequested or f.combatSeconds~=self.outside or r.cinema.controlAcquired then
   self.failed=true;self:log('FAIL outside gate/timer/TPS');return
  end
  self:walk({x=24.35,z=-10.45},true)
  if self.outTime>3 and r.enemy:is_safe_for_cinematic()then
   self.reenter=true;self:log('outside settled frozen='..self.outside..' x='..p.x)
  end
 else
  self:walk(p.x<27 and{x=27.2,z=-10.45}or{x=29.85,z=-11.35},false)
  if o.insideWarehouse and not f.returnFromOutside then
   self.reenteredAt=self.reenteredAt or f.playableSeconds
   if r.enemy.attackAllowed and f.playableSeconds-self.reenteredAt<.70 then self.failed=true;self:log('FAIL reentry grace');return end
   if r.enemy.attackAllowed and f.combatSeconds>self.outside and S.phase=='attack'and not r.cinema.controlAcquired then
    self.done=true;self:log('SPECIAL_FINISHED exit settle reentry TPS fresh engagement')
   end
  end
 end
end
function D:cancel_probe(r,dt)
 local f=r.flow
 if self.receipts.approachTPS then self.approachAge=(self.approachAge or 0)+dt end
 if not self.cancelSent and ((self.switchCase=='cancel_press' and f.touch and not f.committed)or(self.switchCase=='cancel_wait'and f.switchIntent)or(self.switchCase=='cancel_guard'and self.receipts.guard)or
  (self.switchCase=='cancel_approach'and (self.approachAge or 0)>.4))then
  self.key='ESCAPE';self.cancelSent=true;self:log('one real Escape '..self.switchCase);return true
 end
 if not self.cancelSent then return false end
 if f.committed or f.response or r.enemy.disassembly or S.inversionReceipt or self.receipts.lever or self.receipts.E2 or(self.switchCase=='cancel_wait'and self.receipts.acquired)then self.failed=true;self:log('FAIL cancellation committed');return true end
 if f.state=='Combat'and not interaction.session and not r.cinema.controlAcquired and control.can_control_character()then
  local p=position(self.player);self.returnFoot=self.returnFoot or p
  self.down.S=true;self.aim=true;self.dx=2
  if math.abs(p.z-self.returnFoot.z)+math.abs(p.x-self.returnFoot.x)>.23 and r.enemy.attackAllowed then
   self.done=true;self:log('SPECIAL_FINISHED cancel restored movement, TPS and enemy permission')
  end
 end
 return true
end
-- Diagnostic only. After the actual E2 has resolved, inspect the same
-- uninterrupted transfer from a shallow arc. Never move the player, scene,
-- actor clock or a gameplay camera. Ordinary and early routes never enter.
function D:inspect_arc(r,dt)
 local h=r.flow.contactHandle
 if not h or h.shot~='E2' or h.returning then return end
 local view=r.shots.views.E2;local plan=r.enemy.disassemblyPlan;local q=plan.focus
 local function lens(p,a)
  local x,z=p.x-q.x,p.z-q.z
  return {x=q.x+x*math.cos(a)-z*math.sin(a),y=p.y,z=q.z+x*math.sin(a)+z*math.cos(a)}
 end
 local function clear(a,b)
  local x,y,z=b.x-a.x,b.y-a.y,b.z-a.z;local n=math.sqrt(x*x+y*y+z*z)
  if n<.001 then return true end
  if r.shots.query.sweep_sphere({origin=a,direction={x=x/n,y=y/n,z=z/n},distance=n,radius=.15,
   collision_layer='Camera',ignored_transform_id=0xffffffff,include_static=true,include_dynamic=true,
   include_controllers=true,include_triggers=false})then return false end
  for _,v in ipairs(plan.points)do
   local dx,dy,dz=v.x-b.x,v.y-b.y,v.z-b.z;local l=math.sqrt(dx*dx+dy*dy+dz*dz)
   if l<.15 or r.shots.query.raycast({origin=b,direction={x=dx/l,y=dy/l,z=dz/l},distance=l-.025,
    collision_layer='Camera',ignored_transform_id=self.enemy:get_transform_id(),include_static=true,
    include_dynamic=true,include_controllers=true,include_triggers=false})then return false end
  end
  return true
 end
 if not self.arc then
  self.arc={origin=view.position,time=0}
  for _,deg in ipairs({19,-19,12,-12})do
   local prior=view.position;local ok=true
   for i=1,16 do
    local p=lens(view.position,math.rad(deg)*i/16)
    if not clear(prior,p)then ok=false;break end
    prior=p
   end
   if ok then self.arc.angle=math.rad(deg);self:log('DIAGNOSTIC continuous E2 arc degrees='..deg);break end
  end
 end
 local a=self.arc
 if not a.angle or a.time>=2.1 then return end
 a.time=math.min(2.1,a.time+math.min(dt,.05));local u=a.time/2.1
 local p=lens(a.origin,a.angle*u*u*(3-2*u))
 if not clear(view.position,p) or not r.shots:set('E2',p,q,0,self.enemy:get_transform_id()) then
  a.angle=nil;self:log('DIAGNOSTIC arc obstructed, hold last clear view');return
 end
 r.shots.views.E2.points=plan.points
end
function D:on_update(dt)
 self.time=self.time+dt;self.down={};self.key=nil;self.fire=false;self.aim=false;self.dx=0;self.dy=0
 if exists(self.abortPath)then self.failed=true;return end
 if not exists(self.gatePath)then self.time=0;return end
 if self.failed or self.done then return end
 if self.time>135 then self.failed=true;self:log('FAIL timeout, natural route incomplete');return end
 local r=S.warehouseRuntime;if not r then return end
 local flow=r.flow

 if require('street_opening').phase=='Menu'then self.key='ENTER';return end
 self.assetObserved=self.assetObserved or{}
 if S.phase=='attack'then self.assetLastHand=S.attackHand;self.assetLastTime=S.attackTime
 elseif self.assetLastHand then
  if(self.assetLastTime or 0)>(self.assetLastHand=='r'and 2.55 or 3.12)-.10 then
   self.assetObserved[self.assetLastHand]=true;self:log('ASSET_ATTACK_COMPLETE '..self.assetLastHand)
  end
  self.assetLastHand=nil
 end
 if self.stage=='entry'and(self.assetWay or 1)<=5 then
  local goals={{19.1,1},{19.1,-5.2},{23.5,-5.2},{23.5,-10.6},{29.85,-10.65}}
  self.assetWay=self.assetWay or 1
  if control.can_control_character()then
   local g=goals[self.assetWay];local p=position(self.player)
   self:look({x=g[1],y=p.y+1,z=g[2]})
   if self:walk({x=g[1],z=g[2]},false,.35)then self.assetWay=self.assetWay+1;self:log('ASSET_WAYPOINT '..(self.assetWay-1))end
  end
  return
 end

 if flow.closed and (self.switchCase=='story' or self.switchCase=='dark_story' or self.switchCase:match('^reset_')) then self.failed=true;self:log('FAIL closed before withdrawal');return end
 if self.resetRequested then
  if r.enemy.disassembly and self.switchCase=='reset_before' and r.enemy.disassembly.transferred then
   self.failed=true;self:log('FAIL transfer continued after X');return
  end
  if flow.epoch~=self.oldEpoch and flow.state=='Dark' then
   local e=self.enemy;local motor=e:get_cct_comp()
   local function visible(name)return vans.find_object(name):get_render_comp():is_enabled()end
   if r.enemy.disassembly or r.enemy.disassemblyPlan or S.inversionReceipt or flow.committed
    or not e:get_render_comp():is_enabled() or not e:get_physics_comp():is_enabled()
    or not motor:is_enabled() or not motor:is_collision_enabled() or visible('MimicCoat') or visible('MimicThreads')
    or not visible('MimicOutlet') or r.cinema.controlAcquired then
    self.failed=true;self:log('FAIL reset owner/visibility/collision');return
   end
   local p=position(self.player)
   if not self.resetClean and p.x>=25 then self.failed=true;self:log('FAIL missing exterior reset');return end
   if self.switchCase=='reset_after' and self.resetClean and not self.restoredProbe then
    self.restoredProbe=self:probe_body('restored',true)
   end
   self.resetClean=true;self:look({x=36,y=1.35,z=-10.95})
   self:walk(p.x<27.35 and{x=28,z=-10.45}or{x=30.02,z=-11.17})
  elseif self.resetClean and flow.state=='Combat' and control.can_control_character() and not r.cinema.controlAcquired then
   if self.switchCase=='reset_after' and not(self.liveProbe and self.absentProbe and self.restoredProbe)then
    self.failed=true;self:log('FAIL body query controls');return
   end
   self.done=true;self:log('SPECIAL_FINISHED reset cleaned and fresh entry returned TPS')
  end
  return
 end
 local d=r.enemy.disassembly
 if d and self.switchCase=='reset_after' and d.tension and not d.transferred and self.liveProbe==nil then
  self.liveProbe=self:probe_body('standing',true)
 end
 if d and ((self.switchCase=='reset_before' and d.tension and not d.transferred)
   or (self.switchCase=='reset_after' and d.transferred and d.coatSlip)) then
  if d.transferred then self.absentProbe=self:probe_body('retired',false)end
  self.resetRequested=true;self.oldEpoch=flow.epoch;self.key='X'
  self:log('explicit X requested sample='..d.serial..' transferred='..tostring(d.transferred));return
 end
 -- Diagnostic route only. Delay the return request, leaving the real
 -- residue slots, GAF, camera pose and input untouched for two full cycles.
 if self.switchCase=='cycles' and d and not self.holdInstalled then
  self.holdInstalled=true
  local request=r.cinema.request_return
  r.cinema.request_return=function(owner,h,edge)
   if edge=='EndingToGameplay' then
    self.holdStart=self.holdStart or self.time
    if self.time-self.holdStart<8.3 then return nil,'diagnostic_residue_observation' end
   end
   return request(owner,h,edge)
  end
  self:log('DIAGNOSTIC delayed return only for two residue cycles')
 end
 if self.switchCase=='story' and d and flow.response and flow.response.stage=='Unravel' then
  self:inspect_arc(r,dt)
 end
 if self.stage=='residue_retry'then
  local p=position(self.player)
  if flow.state=='Dark'and S.phase=='dormant'and not r.enemy.disassembly and not r.enemy.disassemblyPlan and not S.inversionReceipt
   and control.can_control_character()and p.x<25 and not r.cinema.controlAcquired then
   self.resetAge=(self.resetAge or 0)+dt
   if self.resetAge>.45 then
    self.done=true;self:log('CONTROLLED_ROUTE_FINISHED; explicit X after residue restored Dark, dormant and original TPS at '..p.x)
   end
  end
  return
 end
 self:audit_profile(r)
 self:observe_switch(r);if self.failed then return end
 if self.stage=='switch'then
  local t=interaction.warehouseTarget
  local selected=t and require('interaction_manager').get_selected()==t
  local key=table.concat({tostring(selected),tostring(t and t.lastRefusal),tostring(S.phase),tostring(S.attackPhase),tostring(flow.switchIntent~=nil),tostring(r.input.offered==t),tostring(weapon.pistol and weapon.pistol.nativeLayers.shotReturning)},'/')
  if self.lastSelection~=key then
   local a=interaction.actors[(_G.__demohall_character_state or{}).activeName]
   local p,e=position(self.player),position(self.enemy)
   local function xyz(q)return q and string.format('%.5f,%.5f,%.5f',q.x,q.y,q.z)or'none'end
   self:log('selection motion t='..self.time..' foot='..xyz(p)..' enemy='..xyz(e)..' contactVelocity='..xyz(a and a.contactVelocity)..' moverVelocity='..xyz(a and a.mover.actualVelocity))
   self.lastSelection=key;self:log('selection t='..self.time..' selected/refusal/phase/subphase/waiting='..key..' health='..tostring(flow.observation and flow.observation.health))
  end
 end
 local edge=flow.state~=self.lastFlow
 if edge then self:log('flow='..flow.state..' TPS except named story cuts');self.lastFlow=flow.state end
 if self.stage=='entry' and self.switchCase=='dark_story' then
  if flow.state~='Dark' or flow.entrySeen then self.failed=true;self:log('FAIL expected early Dark route');return end
  local p=position(self.player)
  if p.x<27.6 then self:walk({x=28,z=-10.45},false,.12)
  elseif p.z> -12.08 then self:walk({x=28.12,z=-12.22},true,.08)
  else self.stage='switch' end
 elseif self.stage=='entry'then
  if flow.state=='Dark'then
   local p=position(self.player)
   self:look({x=36,y=1.35,z=-10.95})
   self:walk(p.x<27.35 and{x=28,z=-10.45}or{x=30.02,z=-11.17})
  end
  if flow.state=='Combat'then self.stage='combat';self:log('entry returned; first attack admission remains flow+.75s')end
 elseif self.switchCase:match('^death_')then
  self:failure_route(r,dt)
 elseif self.switchCase=='cover'then self:cover(r,dt)
 elseif self.switchCase=='boundary'then self:boundary(r,dt)
 elseif self.stage=='combat'then
  if flow.state=='Combat'then
   local ep=position(self.enemy);self:look({x=ep.x,y=ep.y+1.12,z=ep.z})
   -- Work across the clear aisle, yield ground on the tell, then reclaim
   -- space during recovery. The same keyboard path handles reload movement.
   local p=position(self.player)
   local range=math.sqrt((p.x-ep.x)^2+(p.z-ep.z)^2)
   if S.phase=='attack'and S.attackTime>.49 and S.attackTime<1.52 then
    if not self.dodgeTarget then
     self.dodgeTarget={x=clamp(p.x-.69,29.42,30.28),z=p.z< -11.46 and -10.98 or -11.99}
    end
    self:walk(self.dodgeTarget,false,.16)
   elseif S.phase~='attack'or S.attackTime>1.63 then
    if range<1.6 then self:walk({x=math.max(29.42,p.x-.35),z=-11.73},false,.14)
    elseif range>2.18 or p.x<29.63 or p.z> -11.14 then
     self:walk({x=clamp(ep.x-1.88,29.72,30.36),z=-11.49},true,.19)
    end
   end
   local h=S.attackHandle
   if h then local k=tostring(h.index)..':'..tostring(h.generation);if not self.attacks[k]then self.attacks[k]=true;self.dodgeTarget=nil;self.attackCount=(self.attackCount or 0)+1;self:log('automatic attack '..self.attackCount)end end
   if self.switchCase~='empty'and weapon.pistol and weapon.pistol.phase=='Holstered'and not self.drawn then self.key='H';self.drawn=true end
   if(self.attackCount or 0)>=2 then self.aim=true end
   if(self.actualShots or 0)>=7 and not self.reloaded and (recovering()or S.phase=='body_recoil')and not weapon.weaponBusy then
    self.key='R';self.reloaded=true;self:log('original R reload request')
   end
   if self.switchCase~='asset_story'and(self.attackCount or 0)>=2 and S.phase=='attack'then
    self.aim=true
    if not weapon.weaponBusy and control.can_control_character()and(S.attackTime or 0)>.26 and (S.attackTime or 0)<1.18 and self.time>(self.lastShot or -100)+1.4 then
     self.fire=true;self.lastShot=self.time;self:log('original RMB/LMB shot request; actual collision receipt required')
    end
   end
   if weapon.pistol and weapon.pistol.phase=='Reloading'and not self.reloadLogged then self.reloadLogged=true;self:log('original weapon reload active')end
  end
  if (self.switchCase~='asset_story'or(self.assetObserved.l and self.assetObserved.r))and(flow.hintSeen or(self.switchCase~='ordinary'and self.switchCase~='cancel_wait'))and flow.state=='Combat'then self.stage='switch';self:log('original TPS route to switch hintSeen='..tostring(flow.hintSeen))end
 elseif self.stage=='switch'then
  if self.switchCase=='attack_recovery'and not self.lampEdge and weapon.pistol and weapon.pistol.phase~='Holstered'and not weapon.weaponBusy then
   if not weapon.pistol.flashlightOn then self.key='L'end
   self.lampEdge=true
  end
  if self.switchCase:match('^cancel_')and self:cancel_probe(r,dt)then return end
  if not self.lastF and(flow.state=='Combat'or flow.state=='Dark'or flow.state=='HintWait')then
   local anchors=require('leon_warehouse_contact_data').anchors;local stand=anchors.stand
   self:look({x=anchors.guardHingeWorld[1],y=1.55,z=anchors.guardHingeWorld[3]})
   if self:walk({x=stand[1],z=stand[3]+.19},true,.065)and not interaction.session then
    self.settle=(self.settle or 0)+dt
    local p=position(self.player);local actor=interaction.actors[(_G.__demohall_character_state or{}).activeName]
    local velocity=actor and actor.mover and actor.mover.actualVelocity
    local speed=velocity and math.sqrt(velocity.x*velocity.x+velocity.z*velocity.z)or math.huge
    local distance=math.sqrt((p.x-stand[1])^2+(p.z-stand[3])^2)
    local target=interaction.warehouseTarget
    local eligibleView=target and r.input:visible(target)
    -- Use normal player aim and a real shot to seek a reaction, then turn back
    -- through the ordinary mouse path. A missed timing window stays incomplete.
    if self.switchCase=='hit_recovery'and not self.hitAttempt and speed<.3 then
     local e=position(self.enemy);local point={x=e.x,y=e.y+1.12,z=e.z}
     self:look(point)
     local uv,shown=self.camera:get_camera_comp():world_to_viewport(point)
     -- Wait for the character to enter the same open aisle. Finish the
     -- observed input frame before turning back toward the interaction.
     local separation=math.sqrt((e.x-p.x)^2+(e.z-p.z)^2)
     if self.sentProbe and self.time-self.sentProbe>.35 then
      self.failed=true;self:log('FAIL no observed reaction during interaction probe');return
     end
     if S.phase=='body_recoil'and r.enemy.recoveryReason=='hit'then self.hitAttempt=true;return end
     if not self.sentProbe and S.phase=='attack'and (S.attackTime or 0)>.28 and separation<3.4 and not weapon.weaponBusy and weapon.pistol.phase=='Aiming'and shown and math.abs(uv.x-.5)<.025 and math.abs(uv.y-.5)<.035 then
      self.fire=true;self.sentProbe=self.time;self:log('switch recovery probe requested original shot')
     end
     return
    end
    local window=self.switchCase=='asset_story'or self.switchCase=='cycles'or self.switchCase=='story'or self.switchCase=='dark_story'or self.switchCase:match('^reset_')or self.switchCase=='ordinary'or self.switchCase=='empty'or self.switchCase:match('^cancel_')or(self.switchCase=='attack_recovery'and recovering())
     or(self.switchCase=='hit_recovery'and S.phase=='body_recoil'and r.enemy.recoveryReason=='hit')
    if (self.switchCase:match('^reset_') or self.switchCase=='cancel_press') and position(self.enemy).x>34 then return end
    if self.settle>.45 and speed<.3 and distance<.55 and eligibleView and window and r.input.offered==target and require('interaction_manager').get_selected()==target then
     self.key='F';self.lastF=self.time;self.attempts=self.attempts+1
     self:log('single_F case='..self.switchCase..' t='..self.time..' phase='..S.phase..' subphase='..tostring(S.attackPhase)
      ..' speed='..speed..' distance='..distance..' visible=true selected='..tostring(require('interaction_manager').get_selected()==target))
    end
   else self.settle=0 end
  end
  if flow.state=='Complete'then self.stage='return_probe';self.probeTime=0;self:log('E2 returned; original WASD/look/aim probes')end
 elseif self.stage=='withdraw'then
  local p=position(self.player)
  local goal=p.x>29.5 and{x=29.15,z=-10.55}or p.x>27.25 and{x=26.92,z=-10.45}or{x=24.35,z=-10.45}
  self:look({x=23,y=1.25,z=-10.45})
  self:walk(goal,false,.20)
  if p.x<24.8 and flow.withdrew and control.can_control_character()and not r.cinema.controlAcquired then
   self.done=true;self:log('CONTROLLED_ROUTE_FINISHED; actual west withdrawal. Review skin, transfer, sound and cuts separately.')
  end
 elseif self.stage=='carry_probe'then
  local prop=weapon.pistol
  self.carryAge=self.carryAge+dt
  if self.carryAge>.6 and not weapon.weaponBusy then
   local expected=({[1]='Holstered',[2]='Equipped',[3]='Holstered',[4]='Equipped'})[self.carryStep]
   if prop.phase==expected then
    if self.carryStep==4 then self.done=true;self:log('CONTROLLED_ROUTE_FINISHED; actual H draw, return and redraw');return end
    self.key='H';self:log('original H carry edge '..self.carryStep)
    self.carryStep=self.carryStep+1;self.carryAge=0
   end
  end
 elseif self.stage=='return_probe'then
  self.probeTime=self.probeTime+dt
  local p=position(self.player);local view=self.camera:get_camera_comp():get_camera_control_snapshot()
  self.probeFoot=self.probeFoot or p
  self.probeFront=self.probeFront or view.resolved.forward
  local moved=math.sqrt((p.x-self.probeFoot.x)^2+(p.z-self.probeFoot.z)^2)
  local f=view.resolved.forward
  local turn=math.abs(angle(math.deg(math.atan(f.z,f.x)-math.atan(self.probeFront.z,self.probeFront.x))))
  self.maxTurn=math.max(self.maxTurn or 0,turn)
  -- Back away from the cabinet wall; pressing forward into it cannot
  -- demonstrate restored movement even when the control token is free.
  if self.probeTime<.52 then self.down.S=true;self.aim=true;self.dx=8
  elseif self.probeTime<.8 then self.aim=true
  elseif self.probeTime<8.1 then
   local hip=vans.find_object('MimicCoat'):get_anim_comp():get_bone_world_position('Pleat_150')
   if hip then self:look(hip)end
  else
   for _,key in ipairs({'acquired','approachTPS','E1','guard','touch','lever','bottom','Box','E2','tension','transfer','coatSlip','silhouetteGone','wetSpread','firstTugSettled','loop','poseReady','returnedTPS'})do
    if not self.receipts[key]then self.failed=true;self:log('FAIL missing single F receipt '..key);return end
   end
   self:log('return input displacement='..moved..' yawChange='..self.maxTurn..' phase='..tostring(weapon.pistol and weapon.pistol.phase))
   if moved<.12 or self.maxTurn<1 or not control.can_control_character()then self.failed=true;self:log('FAIL return movement or look');return end
   if not self.checkedProfile then self.failed=true;self:log('FAIL no profile restoration');return end
   if self.switchCase=='story' and (not self.arc or not self.arc.angle or self.arc.time<2.1)then
    self.failed=true;self:log('FAIL diagnostic arc incomplete');return
   end
   if self.attempts~=1 then self.failed=true;self:log('FAIL expected exactly one F');return end
   if (weapon.pistol.flashlightOn==true)~=self.lightBefore then self.failed=true;self:log('FAIL returned light state');return end
   if self.switchCase=='attack_recovery'and not self.lightBefore then self.failed=true;self:log('FAIL expected lit carry');return end
   if self.switchCase=='empty'then
    self.stage='carry_probe';self.carryAge=0;self.carryStep=1
   elseif self.switchCase=='attack_recovery'or self.switchCase=='asset_story'then
    self.stage='residue_retry';self.key='X';self:log('explicit X checkpoint after two observed residue cycles')
   else self.stage='withdraw';self:log('withdraw on original TPS')end
  end
 end
 if edge then self.edgeAuditUntil=self.time+.14 end
 if self.time<(self.edgeAuditUntil or 0)or self.time>(self.lastTrace or 0)+.25 then
  self.lastTrace=self.time;local p=position(self.player);local c=self.camera:get_camera_comp():get_camera_control_snapshot()
  self:log(string.format('sample t=%.3f actor=%.4f,%.4f,%.4f cameraFrame=%s flow=%s enemy=%s',self.time,p.x,p.y,p.z,tostring(c and c.frame),flow.state,S.phase))
  if c and c.completed then
   local function vec(v)return v and string.format('%.4f,%.4f,%.4f',v.x,v.y,v.z)or'missing'end
   local function view(v)return v and table.concat({vec(v.position),vec(v.forward),vec(v.up),tostring(v.fov)},'/')or'missing'end
   local f=require('camera_follow').get_completed_observation(c.frame)
   if self.switchCase=='cover'and flow.state=='Combat'then
    local lens=c.resolved.position;local head=self.player:get_anim_comp():get_bone_world_position('head')
    local block=head and r.handoff:cast(lens,head)
    self:log('shelf frame='..c.frame..' headBlock='..tostring(block and block.object_name)..' side='..tostring(f and f.shoulderWeight)..' queries='..tostring(f and f.queries))
   end
   local function screen(object,bone)
    local point=object:get_anim_comp():get_bone_world_position(bone)
    if not point then return 'missing'end
    local uv,shown=self.camera:get_camera_comp():world_to_viewport(point)
    local a,b=c.resolved.position,c.resolved.forward
    local depth=(point.x-a.x)*b.x+(point.y-a.y)*b.y+(point.z-a.z)*b.z
    return string.format('%.3f,%.3f,z%.3f,%s',uv and uv.x or -1,uv and uv.y or -1,depth,tostring(shown))
   end
   self:log('framing frame='..c.frame..' near='..tostring(c.resolved.nearClip)
    ..' playerHead='..screen(self.player,'head')..' enemyHead='..screen(self.enemy,'head')
    ..' left='..screen(self.enemy,'hand_l')..' right='..screen(self.enemy,'hand_r')
    ..' shoulder='..tostring(f and f.shoulderWeight)..' changes='..tostring(f and f.sideChanges)
    ..' torsoBlocked='..tostring(f and f.torsoBlocked)..' collisionBlocked='..tostring(f and f.blocked)
    ..' unresolved='..tostring(f and f.unresolved)..' queries='..tostring(f and f.queries)..' aim='..tostring(f and f.aiming))
   self:log('view frame='..c.frame..' base='..view(c.base)..' gameplay='..view(c.gameplay)..' resolved='..view(c.resolved)
    ..' side='..tostring(f and f.shoulderWeight)..' blockedTorso='..tostring(f and f.torsoBlocked)..' aiming='..tostring(f and f.aiming)..' follow='..vec(f and f.position)..' velocity='..vec(f and f.velocity)..' owner='..tostring(f and f.owner)
    ..' health='..tostring(flow.observation and flow.observation.health)..' engaged='..tostring(flow.observation and flow.observation.engaged)..' playable='..flow.playableSeconds..' combat='..flow.combatSeconds
    ..' hudHidden='..tostring(r.hudHidden)..' cinematic='..tostring(r.cinema.controlAcquired==true))
  end
  if flow.state=='Combat'and self.time<(self.edgeAuditUntil or 0)then
   local ok,detail=r:entry_lines(p)
   self:log('returned TPS sight='..tostring(ok)..' '..detail..' actualSeen='..tostring(r.enemy.sense and r.enemy.sense.visible))
  end
  if flow.state=='EntryWait'then
   local a=interaction.actors[(_G.__demohall_character_state or{}).activeName];local m=a and a.mover
   local stop=m and m.warehouseEntryStop;local wh=stop and stop.warehouse;local velocity=m and m.actualVelocity
   self:log(string.format('entry_gate stopReady=%s facts=%s error=%s phase=%s base=%s clock=%s fade=%s velocity=%s,%s,%s playerSafe=%s space=%s',tostring(stop and stop.ready),tostring(r.actor.entryFacts~=nil),tostring(r.actor.entryError),tostring(wh and wh.approachStep),tostring(m and m.base),tostring(m and m.clock),tostring(m and m.fade),tostring(velocity and velocity.x),tostring(velocity and velocity.y),tostring(velocity and velocity.z),tostring(r.flow.observation and r.flow.observation.playerSessionSafe),tostring(r.flow.observation and r.flow.observation.entrySpaceClear)))
  end
 end
end
function D:on_disable()
 if self.monitor and vans.action.try_activate==self.monitor then vans.action.try_activate=self.activate end
 if vans.postprocess.update_override==self.pass then vans.postprocess.update_override=self.submit end
 if vans.input==self.proxy then vans.input=self.native end
 for _,s in ipairs(self.subs or{})do vans.action.unsubscribe_action_event(s)end
 self:log('STOP restored original input')
end
D.on_destroy=D.on_disable
D.__fields.scenario={type='string',default='normal'}
local startInstalled=D.on_start
function D:on_start() self.abortPath=self.gatePath..'.abort';self.switchCase="asset_story";startInstalled(self);vans.log('[KimodoAttackNative] START installed full route')end

local updateInstalled=D.on_update
function D:on_update(dt)
 updateInstalled(self,dt)
 if self.failed then error('Installed full route failed; see WarehouseSequenceRoute diagnostics')end
 if self.done and not self.installedDone then self.installedDone=true;vans.log('[KimodoAttackNative] DONE installed full route')end
end

return{Driver=D}
