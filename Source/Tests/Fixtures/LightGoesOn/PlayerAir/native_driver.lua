-- Same-project Editor fixture. Normal input drives the opening/walk/jumps.
-- Explicit CCT placement sets up small/large drop cases; gravity/contact stay native.
local runtime=require('demohall_runtime')
local actors=require('leon_interaction_state').actors
local opening=require('street_opening')
local D={__fields={gatePath={type='string',default=''},movingDrops={type='bool',default=false}}}
local cases={{'idle',1},{'walk',1.8},{'jump_stand',1.8},{'jump_walk',2},
 {'drop_02',1,.02},{'drop_05',1,.05},{'drop_10',1,.10},{'drop_20',1,.20},
 {'fall_80',1.5,.80},{'reset_fall',1.5,1.0},{'resume_walk',1.8}}
local function exists(p)local f=io.open(p,'rb');if f then f:close();return true end;return false end
function D:log(s)vans.log('[PlayerAirNative] '..s)end
function D:on_start()
 self.player=assert(vans.find_object('SurvivalCharacter'));self.cct=self.player:get_cct_comp()
 self.native=vans.input;self.down={};self.key=nil;self.caseIndex=0;self.time=0;self.total=0;self.sample=0
 local d=self
 self.proxy=setmetatable({is_key_down=function(k)return d.down[k]==true end,
  is_key_pressed=function(k)return d.key==k end,is_key_released=function()return false end,
  is_mouse_button_down=function()return false end,is_mouse_button_pressed=function()return false end,
  is_mouse_button_released=function()return false end,get_mouse_delta=function()return 0,0 end},{__index=self.native})
 vans.input=self.proxy;self:log('START awaiting capture gate')
end
function D:next_case()
 self.caseIndex=self.caseIndex+1;self.time=0;self.sample=0;self.jumpPressed=false;self.resetDone=false
 self.down={};self.key=nil
 local c=cases[self.caseIndex]
 if not c then self.done=true;self:log('DONE');return end
 self.case=c;self.start=self.player:get_transform():get_position()
 if c[3]then
  local p=self.cct:get_position();self.anchor={x=p.x,y=p.y,z=p.z}
  self.cct:set_position({x=p.x,y=p.y+c[3],z=p.z})
  self.mover:reset_air_state()
 end
 self:log('CASE '..c[1])
end
function D:on_update(dt)
 self.key=nil
 if self.done then return end
 self.total=self.total+dt
 if not exists(self.gatePath)then return end
 if not runtime.can_control_character()then
  if opening.phase=='Menu'then self.key='ENTER'end
  if self.total>24 then error('PlayerAir native opening did not release control')end
  return
 end
 self.mover=actors.SurvivalCharacter and actors.SurvivalCharacter.mover
 if not self.mover then return end
 if self.caseIndex==0 then self:next_case()end
 local c=self.case;local name=c[1];self.time=self.time+dt
 self.down=(name=='walk'or name=='jump_walk'or name=='resume_walk')and{W=true,LEFT_ALT=true}or{}
 if self.movingDrops and c[3]and name:match('^drop_')then
  self.down={W=true,LEFT_ALT=name~='drop_20'} -- last small drop uses ordinary running.
 end
 if (name=='jump_stand'or name=='jump_walk')and self.time>.15 and not self.jumpPressed then
  self.key='SPACE';self.jumpPressed=true;self:log('SPACE '..name)
 end
 if name=='reset_fall'and self.time>.24 and not self.resetDone then
  self.cct:set_position(self.anchor);assert(self.mover:restore_checkpoint_stance())
  self.resetDone=true;self:log('RESET_STANCE')
 end
 self.sample=self.sample+dt
 if self.sample>=.025 then
  self.sample=0
  local p=self.player:get_transform():get_position();local v=self.mover.airVelocity or{}
  self:log(string.format('SAMPLE %s %.5f %.5f %.5f %.5f %d %d %d %d %.5f',name,self.time,p.x,p.y,p.z,
   self.cct:is_grounded()and 1 or 0,self.mover.airActive and 1 or 0,
   self.mover.landClock and 1 or 0,self.mover.airJump and 1 or 0,v.y or 0))
 end
 if self.time>=c[2]then
  local p=self.player:get_transform():get_position()
  self:log(string.format('END %s distance=%.4f',name,math.sqrt((p.x-self.start.x)^2+(p.z-self.start.z)^2)))
  self:next_case()
 end
end
function D:on_destroy()
 if vans.input==self.proxy then vans.input=self.native end
 self:log('STOP restored original input')
end
return{Driver=D}
