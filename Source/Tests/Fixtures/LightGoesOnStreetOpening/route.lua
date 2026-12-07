local O=require('street_opening')
local S=require('slice_state')
local R=require('demohall_runtime')
local follow=require('camera_follow')
local D={__fields={mode={type='string',default='story'},gatePath={type='string',default=''}}}
local function log(s)vans.log('[StreetReview] '..s)end
local function vec(v)return string.format('%.6f,%.6f,%.6f',v.x,v.y,v.z)end
local function cast(a,b,r,layer)
 local x,y,z=b.x-a.x,b.y-a.y,b.z-a.z
 local n=math.sqrt(x*x+y*y+z*z)
 local q={origin=a,distance=math.max(.0001,n),direction=n>.0001 and {x=x/n,y=y/n,z=z/n} or {x=0,y=1,z=0},
 collision_layer=layer or 'Camera',include_static=true,include_dynamic=true,include_controllers=false,include_triggers=false}
 if layer=='Player' then q.ignored_transform_id=vans.find_object('Arrival_SUV_BodyRoot'):get_transform_id() end
 if r then q.radius=r;return vans.physics_query.sweep_sphere(q) end
 return vans.physics_query.raycast(q)
end
function D:on_start()
 self.t=0;self.next=0;self.step=1
 self.d=setmetatable({switchCase=self.mode=='ordinary' and 'ordinary' or 'story',gatePath=self.gatePath,abortPath=''},{__index=warehouseDriver})
 self.d:on_start()
 local held=self.d.proxy.is_mouse_button_down
 self.d.proxy.is_mouse_button_down=function(k)
  if self.mode=='long' and k=='LEFT' and O.phase=='Release' and O.age<.65 then return true end
  return held(k)
 end
 self.startEvents=vans.ui.on_action('game.start',function()log('game.start')end)
end
function D:on_update(dt)
 local d=self.d;self.t=self.t+dt
 local s=d.camera:get_camera_comp():get_camera_control_snapshot()
 local p=d.player:get_cct_comp():get_capsule_state().center
 local w=S.warehouseRuntime
 if not s or not s.completed or not w then return end
 local v=s.resolved;local a=v.position;local f=follow.get_completed_observation(s.frame)
 if self.t>=self.next then
  self.next=self.t+.4
  if O.phase=='Menu' or O.phase=='Release' then
   local anim=d.player:get_anim_comp()
   local head=anim:get_bone_world_position('head')
   local left=anim:get_bone_world_position('foot_l')
   local right=anim:get_bone_world_position('foot_r')
   if head and left and right then log('idle '..O.phase..' '..vec(head)..' '..vec(left)..' '..vec(right)) end
  end
  log(string.format('t=%.3f %s cct=%s view=%s state=%s combat=%.4f enemy=%s clock=%.3f step=%d shots=%d',self.t,O.phase,vec(p),vec(a),w.flow.state,w.flow.combatSeconds,S.phase,S.time,self.step,d.actualShots or 0))
 end
 if f and (O.phase=='Approach' or O.phase=='Release' or (R.is_game_started() and (self.play or 0)<.4)) then
  local hit=cast(self.last or a,a,.16)
  local sight=cast(a,{x=p.x,y=p.y+.42,z=p.z})
  log(string.format('lens %.4f %s %d %s %s %s %.5f %s %s %s %s %.2f %.2f',self.t,O.phase,s.frame,vec(a),vec(v.forward),vec(v.up),v.fov,vec(f.position),vec(f.rotation),hit and tostring(hit.object_name) or '-',sight and tostring(sight.object_name) or '-',f.mouseDX,f.mouseDY))
  self.last=a
 end
 if self.route then d:on_update(dt);return end
 d.key=nil;d.down={};d.fire=false;d.aim=false;d.dx=0;d.dy=0
 if not R.is_game_started() then
  if O.phase=='Menu' then
   if not self.ground then
    self.ground=true
    local car=vans.find_object('Arrival_SUV_BodyRoot'):get_transform():get_position()
    for _,x in ipairs({-1.135,1.504})do for _,z in ipairs({-.78,.78})do
     local h=cast({x=car.x+x,y=.01,z=car.z+z},{x=car.x+x,y=-1,z=car.z+z},nil,'Player')
     log('ground '..x..' '..z..' '..tostring(h and h.object_name)..' distance='..tostring(h and h.distance))
    end end
    local saved=S.enemyController.checkpoint.player
    log('checkpoint '..vec(saved.center)..' yaw='..saved.yaw)
   end
   d.down.W=true;d.key='X';d.dx=900
   if O.age>(self.mode=='long' and 95 or 3) then
    if self.mode=='repeat' then d.key='SPACE'
    elseif self.mode=='long' or self.mode=='retry' then d.key='ENTER'
    else
     vans.ui.dispatch('ui.start_game',{source='fixture_action'})
     vans.ui.dispatch('ui.start_game',{source='fixture_duplicate'})
    end
   end
  end
  return
 end
 self.play=(self.play or 0)+dt
 if self.play<.45 then d.key='X';return end
 if self.mode=='long' and self.play<3.6 then
  local lamp=require('leon_survival_state').pistol
  local on=lamp and lamp.flashlightOn==true or false
  if self.light~=on then self.light=on;log('original lamp='..tostring(on)) end
  if not self.equip then self.equip=true;d.key='H'
  elseif self.play>1.65 and not self.on then self.on=true;d.key='L'
  elseif self.play>2.8 and not self.off then self.off=true;d.key='L' end
  if self.play<1.95 then d.down.D=true
  elseif p.z>1.78 then d.down.A=true;d.down.LEFT_ALT=true end
  return
 end
 local goals={{x=19.1,z=1.34},{x=19.1,z=-7.8},{x=21,z=-10.45},{x=24.12,z=-10.45}}
 local goal=goals[self.step]
 if goal then
  if self.step==2 then d:look({x=19.1,y=.8,z=-16})
  elseif self.step>=3 then d:look({x=36,y=1.35,z=-10.95}) end
  if d:walk(goal,false,.32) then self.step=self.step+1 end
 elseif self.mode=='retry' or self.mode=='long' then
  if w.flow.state=='Combat' and not self.sent then self.sent=true;d.key='X';log('warehouse X') end
  if not self.sent and w.flow.state=='Dark' then
   d:look({x=36,y=1.35,z=-10.95});d:walk(p.x<27.35 and {x=28,z=-10.45} or {x=30.02,z=-11.17})
  end
 else self.route=true;log('continue original warehouse fixture') end
end
function D:on_disable()
 if self.startEvents then self.startEvents:unsubscribe()end
 if self.d then self.d:on_disable()end
end
return {Review=D}
