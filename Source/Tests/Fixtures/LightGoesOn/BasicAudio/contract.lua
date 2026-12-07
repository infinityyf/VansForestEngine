-- 真实触发边界：离地/反向/低权重/重复事件不响，材质来自落脚射线而非按键。
package.path='D:/WorkSpace/ForestEngine/LightGoesOnSliceDemoProject/Scripts/?.lua;'..package.path
local started=true
package.loaded.demohall_runtime={is_game_started=function()return started end}
package.loaded.leon_survival_state={baseA='Base_WalkF',baseB='Base_WalkF',directionBlend=0}
local shots={};local ground=true;local light=1;local counts={play=0,stop=0};local gain=.3
local footHeight=.1
local surface={is_valid=function()return true end,get_guid=function()return 'paving' end}
vans={audio={play_one_shot_at=function(id,p,g)
 assert(p.x==2 and p.y==0 and p.z==3);shots[#shots+1]={id=id,gain=g};return true
end},physics_query={raycast=function(q)
 assert(q.ignored_transform_id==99 and q.direction.y==-1)
 return {hit=true,position={x=2,y=0,z=3},object=surface}
end},log=function()end}
local M=require('basic_audio')
local audio={get_volume=function()return gain end,set_volume=function(_,v)gain=v end,play=function()counts.play=counts.play+1 end,stop=function()counts.stop=counts.stop+1 end,is_playing=function()return counts.play>counts.stop end}
local obj={get_audio_comp=function()return audio end,get_point_light_comp=function()return{get_intensity=function()return light end}end,get_spot_light_comp=function()return nil end,
 get_transform=function()return{get_position=function()return{x=2,y=0,z=3}end}end,get_name=function()return'TestLamp'end,
 get_transform_id=function()return 99 end,get_anim_comp=function()return{get_bone_world_position=function()return{x=2,y=footHeight,z=3}end}end,
 get_cct_comp=function()return{is_grounded=function()return ground end}end}
local function instance(def)
 local s=setmetatable({get_object=function()return obj end},{__index=def})
 for k,v in pairs(def.__fields or{})do s[k]=v.default end
 return s
end
local lamp=instance(M.Lamp);lamp.faultSound={guid='fault'};lamp:on_enable();lamp:on_update(.2)
assert(counts.play==1 and #shots==0,'Initial lamp state must not invent a flicker')
lamp:on_update(.2);assert(counts.play==1,'Steady lamp must not retrigger loop')
light=0;lamp:on_update(.2);assert(counts.stop==1 and #shots==1,'Actual off edge must stop hum and play edge')
lamp:on_update(.2);assert(#shots==1,'Steady off state cannot produce electrical noise')
light=1;lamp:on_update(.2);assert(counts.play==2 and #shots==2)
lamp:on_disable();lamp:on_disable();assert(counts.stop==2,'Repeated cleanup must be harmless')
local function ref(g)return{is_valid=function()return true end,get_guid=function()return g end}end
local foot=instance(M.Footsteps)
foot.surfaceAsphalt=ref('asphalt');foot.surfacePaving=ref('paving')
for i=1,3 do foot['surfaceConcrete'..i]=ref('concrete'..i)end
for _,kind in ipairs({'asphalt','paving','concrete'})do for i=1,4 do foot[kind..i]={guid=kind..i}end end
foot:on_enable();local initial=#shots;local event={name='LGO.Foot.L',phase='instant',weight=1,forward=true,value='Base_WalkF'}
foot:on_update(1);assert(#shots==initial,'Time and idle cannot synthesize a footstep')
ground=false;foot:on_animation_event(event);assert(#shots==initial,'Airborne foot marker must be silent')
ground=true;event.forward=false;foot:on_animation_event(event);assert(#shots==initial,'Reverse traversal must be silent')
event.forward=true;event.weight=.1;foot:on_animation_event(event);assert(#shots==initial,'Low-weight blend contribution must be silent')
event.weight=1;event.value='WP_CarryJog';foot:on_animation_event(event);assert(#shots==initial,'Upper-body or old directional clip must not duplicate locomotion footsteps')
event.value='Base_WalkF';footHeight=.2;foot:on_update(.1);footHeight=.1;foot:on_animation_event(event);assert(#shots==initial+1 and shots[#shots].id:find('paving'),'Raycast surface must choose paving')
foot:on_animation_event(event);assert(#shots==initial+1,'Same-foot duplicate in a blend must be suppressed')
local recent=shots[#shots].id;foot:on_update(.3);foot:on_animation_event(event);assert(#shots==initial+1,'Without a real foot lift, a later blend event must remain silent')
footHeight=.2;foot:on_update(.1);footHeight=.1;foot:on_animation_event(event);assert(#shots==initial+2 and shots[#shots].id~=recent,'Consecutive material variants must not repeat')
footHeight=.18;foot:on_landed({velocity={y=-2}});assert(#shots==initial+3,'Confirmed CCT landing must survive a one-frame visual foot lag')
started=false;foot:on_update(.3);foot:on_animation_event(event);assert(#shots==initial+3,'Menu animation cannot produce gameplay feet')
foot:on_disable();foot:on_disable()
print('BASIC_AUDIO_BOUNDARY_CONTRACT_PASS')
