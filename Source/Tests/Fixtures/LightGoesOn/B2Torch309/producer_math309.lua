-- Execute real candidate modules with fail-fast native object/GAF doubles.
local candidate=assert(arg[1],'candidate directory required')
local project=assert(arg[2],'source project required')
package.path=candidate..'/Scripts/?.lua;'..project..'/Scripts/?.lua;'..package.path
local Controller=require('leon_survival_controller').LeonPistol
local Context=require('leon_interactions')
local runtime=require('demohall_runtime')
local interactions=require('interaction_manager')
local state=require('leon_survival_state')
local slice=require('slice_state')
local character=_G.__demohall_character_state
local camera_follow=require('camera_follow')
local total=0
local function near(a,b)assert(math.abs(a-b)<1e-7,tostring(a)..' ~= '..tostring(b))end
local function test(name,fn)
 fn();total=total+1;print('PASS '..name)
end
local function new_case()
 runtime.reset();runtime.begin_game();interactions.reset();Context.reset()
 for k in pairs(state)do state[k]=nil end
 character.activeName='SurvivalCharacter';character.fullBodyActionActive=false;character.upperBodyAttackActive=false
 character.pistolAimOwnerGuid=nil;character.equippedWeaponOwnerGuid=nil;slice.contact=nil
 local c={live=true,logs={},events={},values={},key={},right=false,stats={sub=0,unsub=0,cancel=0,activate=0,bind=0},callbacks={}}
 local function event(kind,value)
  assert(c.live,'native mutation after owner invalid: '..kind)
  c.events[#c.events+1]={kind,value}
  if kind:sub(1,6)=='float:'then c.values[kind:sub(7)]=value end
 end
 local function access(name)assert(c.live,'native child access after owner invalid: '..name)end
 c.anim={set_float=function(_,k,v)event('float:'..k,v)end,set_int=function(_,k,v)event('int:'..k,v)end,
  set_bool=function(_,k,v)event('bool:'..k,v)end,set_trigger=function(_,k)event('trigger',k)end,
  set_vector3=function(_,k,x,y,z)event('vector:'..k,{x=x,y=y,z=z})end,
  save_active_pose_snapshot=function(_,k)event('snapshot',k)end,
  restart_layer=function(_,k)event('restart',k)end,
  set_root_motion_enabled=function(_,v)event('root',v)end,
  get_bone_world_position=function()access('bone');return {x=0,y=-1,z=0}end,
  is_graph_set_transitioning=function()access('graph transition');return false end,
  get_active_graph_set=function()access('graph set');return 'graph-set-default'end}
 c.motor={is_grounded=function()access('grounded');return true end,
  get_capsule_state=function()access('capsule');return {crouched=false,walkable_floor_cosine=.7,collision_layer=1,transform_id=1}end,
  clear_motion_intent=function()event('clear_motion',true);return true end,
  seed_motion_velocity=function()event('seed_velocity',true)end,
  set_facing_yaw=function()event('facing',true)end,
  initialize_contact_state=function()event('contact',true)end}
 c.object={is_valid=function()return c.live end,get_name=function()access('name');return 'SurvivalCharacter'end,
  get_guid=function()access('guid');return 'owner'end,
  get_anim_comp=function()access('animation');return c.anim end,
  get_cct_comp=function()access('motor');return c.motor end,
  get_transform=function()access('transform');return {
   get_position=function()access('position');return {x=0,y=0,z=0}end,
   get_rotation=function()access('rotation');return {x=0,y=0,z=0}end,
   transform_point=function(_,p)access('transform point');return {x=p.x,y=p.y,z=p.z}end}end}
 c.spot={intensity=0,enabled=true,set_intensity=function(self,v)event('intensity',v);self.intensity=v end,
  set_enabled=function()error('Spot enabled must remain authored true')end}
 c.render={enabled=false,set_enabled=function(self,v)event('visible',v);self.enabled=v end,
  is_enabled=function(self)access('render enabled');return self.enabled end}
 c.gun_render={enabled=true,set_enabled=function(self,v)event('gun_visible',v);self.enabled=v end,
  is_enabled=function(self)access('gun enabled');return self.enabled end}
 c.light={is_valid=function()access('light valid');return c.lightValid~=false end,
  get_spot_light_comp=function()access('spot');return c.spot end}
 c.visual={is_valid=function()access('visual valid');return c.visualValid~=false end,
  get_render_comp=function()access('renderer');return c.render end}
 c.gun={is_valid=function()access('gun valid');return true end,
  get_render_comp=function()access('gun renderer');return c.gun_render end,
  get_anim_comp=function()access('gun animation');return c.anim end,
  bind_to_socket_profile=function(_,o,a,k,checkpoint)
   access('bind');assert(o==c.object and a=='anim');c.stats.bind=c.stats.bind+1;return true end}
 c.camera={is_valid=function()access('camera valid');return true end,
  get_camera_comp=function()access('camera component');return c.cameraComponent end}
 c.cameraComponent={is_user_look_suppressed=function()access('camera suppression');return false end,
  get_resolved_view_forward=function()access('camera forward');return {x=0,y=0,z=-1},true end,
  get_resolved_view_position=function()access('camera position');return {x=0,y=1.6,z=0},true end}
 vans={find_object=function(name)access('find object');assert(name=='MainCamera');return c.camera end,
  physics_query={raycast=function(p)access('raycast');return {normal={x=0,y=1,z=0},position={x=p.origin.x,y=p.origin.y-.25,z=p.origin.z}}end},
  log=function(text)c.logs[#c.logs+1]=text end,input={is_key_pressed=function(k)return c.key[k]==true end,is_key_down=function()return false end,
   is_mouse_button_down=function(k)return k=='RIGHT' and c.right end,is_mouse_button_pressed=function(k)return k=='LEFT' and c.left==true end},
  action={subscribe_action_event=function(g,kind,callback)
    assert(g=='owner' and kind=='ended');c.stats.sub=c.stats.sub+1;c.callbacks[c.stats.sub]=callback;return c.stats.sub end,
   unsubscribe_action_event=function(id)c.stats.unsub=c.stats.unsub+1;c.callbacks[id]=nil end,
   request_cancel=function(g,h)access('GAF cancel');assert(g=='owner' and h);c.stats.cancel=c.stats.cancel+1 end,
   try_activate=function(g,id,payload)
    access('GAF activate');assert(g=='owner' and payload.instigator_guid==g);c.stats.activate=c.stats.activate+1
    return {success=true,handle={index=c.stats.activate,generation=1}}end}}
 local o={get_object=function()return not c.missingOwner and c.object or nil end,
  actionHostOwnerGuid='owner',weaponObject=c.gun,flashlightObject=c.light,flashlightVisualObject=c.visual,
  flashlightIntensity=5,weaponAnimationComponentGuid='anim',weaponHandSocketGuid='hand',weaponLegSocketGuid='leg'}
 for k,f in pairs(Controller.__fields)do if o[k]==nil then o[k]=f.default end end
 setmetatable(o,{__index=Controller});c.pistol=o
 o:on_start();o:on_enable();o.phase='Equipped';o.actions.equipped={index=900,generation=1};o.inputReady=true
 state.equipped=true;state.holding=false;state.weaponBusy=false;state.ownsWeaponAction=false
 c.events={}
 function c:press(key)
  self.key={[key]=true};self.pistol:update_pistol_input();self.key={}
 end
 function c:raise()
  self:press('L');assert(self.pistol.flashlightOn);self.pistol:update_flashlight(.46)
  near(self.pistol.torchWeight,1);near(self.pistol.torchGripWeight,1);assert(self.spot.intensity==5 and self.render.enabled)
 end
 return c
end

local view=dofile(assert(arg[3],'actual camera math result required'))
local c=new_case();local p=c.pistol
c.cameraComponent.get_resolved_view_forward=function()return view.F,true end
c.cameraComponent.get_resolved_view_position=function()return view.C,true end
p.aimCamera=c.cameraComponent;p.phase='Aiming';p.weaponKey='AimLoop';p.aimHeld=true;p.actions.aim={index=901,generation=1};c.right=true
state.equipped=true;state.holding=true
p:on_update(1/60)
local target
for _,event in ipairs(c.events)do if event[1]=='vector:LeonAimTarget'then target=event[2]end end
assert(target,'actual Pistol owner did not submit its world target')
for _,key in ipairs({'x','y','z'})do assert(math.abs(target[key]-view.T[key])<1e-9,key)end
print(string.format('REAL_PISTOL309_SOURCE_VECTOR_PASS T=%.9f,%.9f,%.9f actualControllerOnUpdate=true noRuntimeQaProducerWrite=true nativeAcceptance=false',target.x,target.y,target.z))
p:on_disable()
