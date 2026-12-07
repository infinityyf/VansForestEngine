-- 临时原生输入验证，挂在现角色；只模拟输入，不直接播放声音。
local runtime=require('demohall_runtime')
local state=require('leon_survival_state')
local D={__fields={routeCase={type='string',default='full'}}}
local no=function()return false end
local function report(s,text)vans.log('[BasicAudioTest] '..text..' t='..string.format('%.3f',s.time))end
function D:on_start()
 self.time=0;self.stage=0;self.native=vans.input;self.down={};self.edges={};self.finished=false
 self.mask=setmetatable({is_key_down=function(k)return self.down[k]==true end,
  is_key_pressed=function(k)
   if k=='ENTER'and not runtime.is_game_started()and self.time>2 then return true end
   if self.edges[k]then self.edges[k]=nil;report(self,'INPUT '..k);return true end
   return false
  end,is_key_released=no,is_mouse_button_down=no,is_mouse_button_pressed=no,is_mouse_button_released=no,
  get_mouse_delta=function()return 0,0 end},{__index=self.native});vans.input=self.mask
 self.plan={{'idle',1.5},{'walk',3.0},{'slow',2.5},{'run',2.5},{'crouch_start',1.0},{'crouch_walk',3.0},{'stand',1.2},
  {'jump',2.0},{'equip',3.0},{'torch_on',1.2},{'torch_off',1.2},{'torch_on2',1.2},{'torch_off2',1.2},{'listen',7.0}}
 if self.routeCase=='landing'then self.plan={{'idle',2},{'jump',2.5},{'listen',3}}end
 report(self,'INSTALL')
end
function D:next_stage()
 self.stage=self.stage+1;self.elapsed=0;self.down={};self.edges={};local row=self.plan[self.stage]
 if not row then
  self.finished=true;vans.input=self.native;report(self,'PASS native_input_route');return
 end
 local name=row[1];report(self,'STAGE '..name)
 if name=='walk'or name=='slow'or name=='run'or name=='crouch_walk'then self.down.W=true end
 if name=='slow'then self.down.LEFT_ALT=true;self.down.ALT=true end
 if name=='run'then self.down.LEFT_SHIFT=true;self.down.SHIFT=true end
 if name=='crouch_start'or name=='stand'then self.edges.CTRL=true end
 if name=='jump'then self.edges.SPACE=true end
 if name=='equip'then self.edges.H=true end
 if name:find('torch_')then self.edges.L=true end
end
function D:on_update(dt)
 self.time=self.time+math.max(0,dt)
 if self.finished then return end
 if not runtime.is_game_started()then return end
 if self.stage==0 then self:next_stage()end
 self.elapsed=self.elapsed+math.max(0,dt)
 if self.elapsed>=self.plan[self.stage][2]then
  local p=self:get_object():get_transform():get_position()
  report(self,('END %s p=%.3f,%.3f,%.3f grounded=%s torch=%s'):format(self.plan[self.stage][1],p.x,p.y,p.z,tostring(self:get_object():get_cct_comp():is_grounded()),tostring(state.pistol and state.pistol.flashlightOn)))
  self:next_stage()
 end
end
function D:on_disable()
 if vans.input==self.mask then vans.input=self.native end
 if not self.finished then report(self,'INCOMPLETE stopped_before_finish')end
end
D.on_destroy=D.on_disable
return {Driver=D}
