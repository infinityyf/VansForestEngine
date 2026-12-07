-- Lua 5.4 CPU contract. Run lua test_lamps.lua <project Scripts directory>.
-- Only the native component boundary is simulated. State, profile and Lamp are production modules.
package.path=assert(arg[1])..'/?.lua;'..package.path
local state=require('slice_state')
local profile=require('slice_lighting_profile')
local Lamp=require('street_lighting').Lamp
local failed=0
local function test(name,f)
 state.timeOfDay='dusk'
 local ok,msg=pcall(f)
 if not ok then failed=failed+1 end
 print(name,ok and 'PASS' or 'FAIL',tostring(msg or ''):gsub('[\r\n\t]',' '):sub(1,600))
end
local function eq(a,b,what)
 assert(a==b,('%s expected=%s actual=%s'):format(what,tostring(b),tostring(a)))
end
local function setup(power,visible,fault,phase)
 local l={value=power,writes=0}
 function l:get_intensity()return self.value end
 function l:set_intensity(v)self.value=v;self.writes=self.writes+1 end
 local r={visible=visible,writes=0}
 function r:is_enabled()return self.visible end
 function r:set_enabled(v)self.visible=v;self.writes=self.writes+1 end
 local function obj()
  local o={valid=true,renderer=r,light=l}
  function o:is_valid()return self.valid end
  function o:get_render_comp()assert(self.valid,'access to invalid emitter');return self.renderer end
  function o:get_spot_light_comp()return self.light end
  function o:get_name()return 'CPU' end
  return o
 end
 local owner=obj()
 local s=setmetatable({emitter=obj(),faultEnabled=fault,phaseSeconds=phase or 0,enabled=true,
   diagnostics=true,faultCycleSeconds=17.6,get_object=function()return owner end},{__index=Lamp})
 s.messages={};vans={log=function(m)table.insert(s.messages,m)end}
 return s,l,r
end
local function pair(l,r,p,on,where)
 eq(l.value,p,where..' intensity');eq(r.visible,on,where..' lens')
end
test('east_fault_cycle_1ms',function()
 local s,l,r=setup(7,true,true,0);s:on_start()
 local dark,bright,changes=0,0,0;local prev
 -- Midpoints avoid floating-point ambiguities at exact transition times.
 for i=0,17599 do
  s:on_update(i==0 and .0005 or .001)
  local on=(i>=90 and i<180) or (i>=320 and i<410) or (i>=510 and i<640) or i>=1200
  pair(l,r,on and 7 or 0,on,'ms='..i)
  if on then bright=bright+1 else dark=dark+1 end
  if prev~=nil and on~=prev then changes=changes+1 end;prev=on
 end
 eq(dark,890,'off ms');eq(bright,16710,'on ms');eq(changes,7,'transitions before wrap')
 s:on_update(.001);pair(l,r,0,false,'cycle wrap')
 return '17600 samples, off=890ms, on=16710ms, uninterrupted on=16400ms, wrap off'
end)
test('west_phase_and_east_independence',function()
 local w,l,r=setup(6.5,true,true,3.1);local e,b,c=setup(7,true,true,0)
 w:on_start();e:on_start();pair(l,r,6.5,true,'west start');pair(b,c,0,false,'east start')
 w:on_update(14.55);e:on_update(14.55);pair(l,r,0,false,'west shifted dropout');pair(b,c,7,true,'east long on')
 w:on_update(1.2);pair(l,r,6.5,true,'west recovery')
end)
test('center_steady_day_dusk_enabled',function()
 local s,l,r=setup(8,false,false);state.timeOfDay=nil;eq(profile.defaultTimeOfDay,'dusk','default')
 s:on_start();pair(l,r,8,true,'default dusk')
 for i=1,3600 do s:on_update(.01);pair(l,r,8,true,'steady')end
 state.timeOfDay='afternoon';s:on_update(0);pair(l,r,0,false,'day')
 state.timeOfDay='dusk';s:on_update(.01);pair(l,r,8,true,'dusk')
 s.enabled=false;s:on_update(.01);pair(l,r,0,false,'disabled')
 s.enabled=true;s:on_update(.01);pair(l,r,8,true,'re-enabled')
 return '36 seconds steady, day/dusk and enabled switches'
end)
test('invalid_emitter_and_missing_renderer',function()
 local s,l,r=setup(7,true,false);s:on_start()
 s.emitter.valid=false;s:on_update(.02);eq(l.value,0,'invalid emitter')
 s.emitter.valid=true;s:on_update(.02);pair(l,r,7,true,'recovered emitter')
 s.emitter.renderer=nil;s:on_update(.02);eq(l.value,0,'missing renderer')
 s.emitter.renderer=r;s:on_update(.02);pair(l,r,7,true,'recovered renderer')
end)
test('dark_recovery_no_orphan_lens',function()
 local s,l,r=setup(7,true,false);s:on_start();s.emitter.valid=false;s:on_update(.02)
 state.timeOfDay='afternoon';s.emitter.valid=true;s:on_update(.02);pair(l,r,0,false,'day after invalid interval')
end)
test('external_renderer_disable_no_detached_pool',function()
 local s,l,r=setup(7,true,false);s:on_start();r.visible=false;s:on_update(.02)
 pair(l,r,7,true,'exclusive owner restores active lens')
end)
test('stop_restores_both_initial_states',function()
 for _,initial in ipairs({false,true})do
  local s,l,r=setup(6.5,initial,false);state.timeOfDay=initial and 'afternoon' or 'dusk'
  s:on_start();pair(l,r,initial and 0 or 6.5,not initial,'before stop')
  s:on_disable();pair(l,r,6.5,initial,'stop')
 end
end)
test('repeat_stop_destroy_preserves_successor',function()
 local s,l,r=setup(8,false,false);s:on_start();s:on_disable()
 l.value=3.25;r.visible=true;local lw,rw=l.writes,r.writes
 s:on_disable();s:on_destroy();pair(l,r,3.25,true,'successor')
 eq(l.writes,lw,'repeat intensity writes');eq(r.writes,rw,'repeat lens writes')
end)
test('restart_recaptures_new_baseline',function()
 local s,l,r=setup(7,true,true);s:on_start();s:on_disable()
 l.value=4.25;r.visible=false;s:on_start();s:on_update(1.5);pair(l,r,4.25,true,'restart')
 s:on_destroy();pair(l,r,4.25,false,'new baseline')
end)
test('zero_intensity_is_restorable',function()
 local s,l,r=setup(0,false,true);s:on_start();s:on_disable();pair(l,r,0,false,'zero')
end)
test('late_emitter_snapshot_and_restore',function()
 local s,l,r=setup(6.5,false,false);s.emitter.valid=false;s:on_start();eq(l.value,0,'absent at start')
 s.emitter.valid=true;s:on_update(.01);pair(l,r,6.5,true,'late arrival')
 s:on_disable();pair(l,r,6.5,false,'late baseline')
end)
test('steady_no_rewrites_and_external_intensity_drift',function()
 local s,l,r=setup(8,true,false);s:on_start()
 local lw,rw=l.writes,r.writes
 for i=1,240 do s:on_update(1/60)end
 eq(l.writes,lw,'steady light writes');eq(r.writes,rw,'steady lens writes')
 l.value=1;s:on_update(.02);pair(l,r,8,true,'external intensity drift')
end)
test('exact_fault_edges',function()
 local fault=require('street_lighting').fault_is_on
 for _,v in ipairs({{0,false},{.09,true},{.18,false},{.32,true},{.41,false},{.51,true},{.64,false},{1.20,true}})do
  eq(fault(v[1]),v[2],'edge '..v[1])
  if v[1]>0 then eq(fault(v[1]-1e-7),not v[2],'before '..v[1])end
 end
end)
if failed>0 then os.exit(1)end


