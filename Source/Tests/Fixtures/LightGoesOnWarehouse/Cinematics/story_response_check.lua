-- Offline event-order checks only. No engine, asset contact or visual acceptance.
local Flow=require('warehouse_flow')
local Cinema=require('warehouse_cinema')
local fov=34
local frame,wrong,offscreen=1,false,false
local p={x=1,y=2,z=3};local dir={x=1,y=0,z=0}
local function yes()return true end
local function none()return false end
local function stub(t)return setmetatable(t or {},{__index=function()return yes end})end
vans={log=function()end,timeline={play=yes,stop=yes,state=function()return true,64000 end}}
local cam={notify_camera_cut=yes,world_to_viewport=function()return {x=.5,y=.5},not offscreen end,
 get_camera_control_snapshot=function()return {completed=true,frame=frame,resolved={
 position=wrong and dir or p,forward=dir,up={x=0,y=1,z=0},fov=fov}}end}
local function setup()
 fov=34;local events={};local r={epoch=1,revision=7}
 local e=stub({begin_box_response=function()events.box=(events.box or 0)+1;return true end,
  read_disassembly=function()return r end,begin_disassembly=function()events.start=(events.start or 0)+1;return true end,
  release=function()events.released=true end})
 local c=Cinema.new({Reaction=2},{get_camera_comp=function()return cam end},stub(),stub())
 c.coverage_ready=yes
 c.request_return=function()events.returned=true;return {}end
 c.stop_all=yes;c.restore_resolved_gameplay=yes
 local cfg
 local i=stub({is_busy=none,is_pose_restoring=none,configure_warehouse_switch=function(x)cfg=x;return true end})
 local a=Flow.new({enemy=e,actor=stub(),cinema=c,interactions=i,actions=stub(),presentation=stub({
  cue=function(_,name)events[name]=(events[name] or 0)+1;error('muted device')end,
  set_lighting=function(_,phase)events.light=phase end})})
 a.epoch=1;a.state='Combat';a.entrySeen=true;a:bind_switch()
 local o={insideWarehouse=true,playerSessionSafe=true,health=100,inversionComplete=true}
 a.observation=o
 local t={object={get_guid=function()return 'target'end}}
 local s={revision=7,actor={object={get_guid=function()return 'actor'end}}}
 assert(cfg.on_acquired(t,s));cfg.on_guard_opened(t,s)
 local v={position=p,forward=dir,points={p}}
 a.contactHandle={tracking=true,component=1,views={E1=v,E2=v},prepare=function(shot)fov=46;events[shot]=true;return true end}
 local touch={session=7,actorGuid='actor',targetGuid='target',hand='left',marker='LeverContact',time=1,error=.003}
 local lock={session=7,actorGuid='actor',targetGuid='target',hand='left',marker='LeverLatched',time=1.2,error=.003,
             continuous=true,atStop=true,angle=22.179,stopAngle=22.18}
 local function step(n,frozen)
  for _=1,n do if not frozen then frame=frame+1 end;a:update(.025,o) end
 end
 return a,cfg,t,s,touch,lock,r,events,step
end
do
 local a,b,t,s,p,l,r,e,step=setup()
 assert(not b.on_lever_latched(t,s,l))
 p.hand='right';assert(not b.on_lever_contact(t,s,p));p.hand='left'
 assert(b.on_lever_contact(t,s,p));step(20);assert(not e.box and not a.committed)
 for k,v in pairs({session=8,actorGuid='other',targetGuid='other',continuous=false,atStop=false,
                    angle=53,error=.02,time=.8,hand='right'})do
  local old=l[k];l[k]=v;assert(not b.on_lever_latched(t,s,l),k);l[k]=old
 end
 b.on_released(t,s,true,'cancel',{})
 assert(not b.on_lever_latched(t,s,l) and not a.committed)
end
do
 local a,b,t,s,p,l,r,e,step=setup()
 assert(b.on_lever_contact(t,s,p) and b.on_lever_latched(t,s,l))
 assert(not b.on_lever_latched(t,s,l))
 b.on_released(t,s,false,'pose',{poseReady=true})
 step(1);assert(e.box==1 and e.Lever==1 and e.Inversion==1 and e.light=='AfterInversion')
 step(30,true);assert(not e.Box)
 wrong=true;step(15);wrong=false;assert(not e.Box)
 step(8);assert(e.Box and not e.E2)
 step(22);assert(not e.E2)
 r.leadResponding=true;offscreen=true;step(18);offscreen=false;assert(not e.E2)
 step(16);assert(e.E2 and not e.start)
 step(6);assert(e.start==1 and not e.returned)
 r.tension=2;r.coatSlip=3;r.silhouetteGone=4;r.wetSpread=5
 step(30);assert(not e.returned)
 r.firstTugSettled=6;step(1);step(8,true);assert(not e.returned)
 step(1);assert(e.returned and a.state=='EndingReturn' and e.box==1 and e.start==1)
end
for _,fault in ipairs({'stale','lost','timeout','death','reset'})do
 local a,b,t,s,p,l,r,e,step=setup()
 assert(b.on_lever_contact(t,s,p) and b.on_lever_latched(t,s,l));step(2)
 if fault=='reset' then
  assert(a:reset(false));assert(not b.on_lever_latched(t,s,l) and not a.response and not a.committed)
 else
  if fault=='stale'then r.revision=8 elseif fault=='lost'then r.failed=true
  elseif fault=='death'then a:update(.02,{dead=true}) end
  step(485);assert(a.closed and not e.returned and not a.response)
 end
end
do
 local a,b,t,s,p,l,r,e,step=setup()
 assert(b.on_lever_contact(t,s,p) and b.on_lever_latched(t,s,l))
 r.leadResponding=true;step(40);assert(e.start)
 r.tension=4;r.coatSlip=3;step(1);assert(a.closed and e.released and not e.returned)
end
do
 local a=setup();a.state='Complete'
 a:update(.02,{westX=26,portalX=25.325})
 a:update(.02,{westX=25.30,portalX=25.325,atWestDoor=true})
 assert(a.withdrew)
end
do
 package.path='Scripts/?.lua;'..package.path
 local blocked=false
 local t={transform_point=function(_,v)return v end,set_position=yes,set_rotation=yes}
 vans.find_object=function()return {is_valid=yes,get_guid=function()return "b51d20a9-f18d-573d-97f6-911fc480afa2" end,get_transform=function()return t end}end
 local q=require('warehouse_shot_binding').new({sweep_sphere=function()return blocked end,raycast=none})
 assert(q:equipment({x=.15,y=-.71,z=.16}))
 assert(q.views.E2.position.y<-.5)
 blocked={transform_id=19};assert(not q:equipment({x=.15,y=-.71,z=.16}))
end
print('PASS offline latch, cancellation, muted cue, real-frame gates, ordered residue, release, stale, failure, timeout, death and retry')
-- The real camera/Follow handoff logic consumes simulated observations.
do
 local o={frame=11,criticalPoints={dir},follow={ownerMatches=true,stateFresh=true,velocityFresh=true,actual={position=p}},
  actor={readyForControl=true,motionOwnerReleased=true},input={mouseEpochFresh=true,receiverReady=true}}
 local function view()return {position=p,forward=dir,up={x=0,y=1,z=0},frame=o.frame,fov=56}end
 o.liveGameplay=view();o.resolved=view();o.base=view()
 local wall=true
 local h=require('warehouse_handoff').new(function()return o end,{raycast=none,sweep_sphere=function()return wall end})
 local releases=0
 local runtime={release_control=function()releases=releases+1 end,controls_locked=none,is_game_started=yes,set_mode=yes}
 local c=Cinema.new({},{},runtime,h);c.controlAcquired=true
 local token={component=2,segment='Reaction'}
 assert(not c:request_return(token,'EndingToGameplay') and token.component==2)
 wall=false;assert(c:request_return(token,'EndingToGameplay') and token.component==nil)
 assert(not c:sample(token).gameplayViewRestored)
 o.frame=12;o.liveGameplay=view();o.resolved=view();o.base=view()
 for _,bad in ipairs({{o.resolved,'frame',11},{o.resolved,'fov',34},{o.resolved,'position',dir},
  {o.resolved,'forward',p},{o.resolved,'up',dir},{o.actor,'poseRestoring',true},
  {o.follow,'velocityFresh',false},{o.input,'mouseEpochFresh',false}})do
  local old=bad[1][bad[2]];bad[1][bad[2]]=bad[3]
  assert(not c:sample(token).gameplayViewRestored,bad[2]);bad[1][bad[2]]=old
 end
 assert(c:sample(token).gameplayViewRestored)
 c:restore_resolved_gameplay();c:restore_resolved_gameplay();assert(releases==1)
end
-- At F, prediction must not move either virtual camera. A rack can block
-- a lateral silhouette point while the ray to the centre is still clear.
do
 local writes=0
 local t={transform_point=function(_,v)return v end,get_position=function()return {x=0,y=0,z=0}end,
  get_rotation=function()return {y=180}end,set_position=function()writes=writes+1 end,set_rotation=yes}
 local obj={is_valid=yes,get_transform_id=function()return 5 end,get_transform=function()return t end,
  get_guid=function()return 'b51d20a9-f18d-573d-97f6-911fc480afa2'end}
 vans.find_object=function()return obj end
 package.loaded.leon_warehouse_contact_data={anchors={stand={0,0,0},facingYaw=180,
  guardRimLocal={0,1.4,-.45},leverPadLocal={0,1.35,-.45}}}
 local target={object=obj,leverObject=obj}
 local plan={focus={x=0,y=.9,z=0},outlet={x=.15,y=-.71,z=.16},
  points={{x=0,y=1.7,z=0},{x=.23,y=1,z=0},{x=-.23,y=1,z=0},{x=.22,y=.17,z=0},{x=-.22,y=.17,z=0}}}
 local rack=false
 local q=require('warehouse_shot_binding').new({raycast=none,sweep_sphere=function(r)
  if r.ignored_transform_id~=5 then assert(r.ignored_transform_id==0xffffffff) end
  if rack and r.distance>.1 then return {transform_id=90,object_name='rack'} end
 end})
 assert(q:coverage(target,obj,obj,plan,true));assert(writes==0 and not q.views.E2)
 rack=true;local ok,why=q:coverage(target,obj,obj,plan,true)
 assert(not ok and why=='silhouette' and writes==0)
end
-- A blocked left-hand shot after approach must exit via B exactly once.
do
 local a,b,t,s,p,l,r,e,step=setup()
 a.contactHandle=nil;a.p.cinema.coverage_ready=none
 local cancelled=0
 a.p.actor.cancel_switch=function(_,owned)assert(owned==s);cancelled=cancelled+1;return true end
 b.on_contact_started(t,s);assert(cancelled==0);step(3)
 assert(cancelled==1 and not a.committed and not e.box)
 b.on_released(t,s,true,'camera',{poseReady=true});step(1)
 assert(a.state=='Combat' and not a.closed)
end
-- Loss after latch is a failed shot. Retire the prior generation, release
-- camera and effects, retain steady lamps and expose explicit retry.
for _,mode in ipairs({'box','reaction','owner_error','timeline'})do
 local a,b,t,s,p,l,r,e,step=setup()
 local stopped,restored,cleaned=0,0,0
 a.p.cinema.stop_all=function()stopped=stopped+1 end
 a.p.cinema.restore_resolved_gameplay=function()restored=restored+1 end
 a.p.presentation.release=function()cleaned=cleaned+1 end
 r.leadResponding=true
 if mode=='owner_error' then a.p.enemy.release=function()e.released=true;error('retired owner')end;a.p.enemy.read_disassembly=function()error('lost device')end
 elseif mode=='timeline' then vans.timeline.state=function()return 'Error' end
 else a.contactHandle.prepare=function(shot)fov=46;return shot~=(mode=='box' and 'Box' or 'E2')end end
 assert(b.on_lever_contact(t,s,p) and b.on_lever_latched(t,s,l))
 step(40);vans.timeline.state=function()return true,64000 end
 assert(a.closed and not e.returned and not e.start and e.released and e.light=='AfterInversion')
 assert(stopped==1 and restored==1 and cleaned==1)
 assert(a:reset(false) and not a.committed and not b.on_lever_latched(t,s,l))
end
print('PASS non-mutating coverage, pre-lock cancellation, post-lock failure recovery, native Follow owner gates with simulated observations')
