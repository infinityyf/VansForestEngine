-- 仅用于原生验收：等原项目菜单就绪后，脉冲一次原 Enter 输入。
local D={}
function D:on_start()
 self.native=vans.input
 local driver=self
 self.proxy=setmetatable({is_key_pressed=function(key)
  if key=='ENTER' and driver.pulse then return true end
  return driver.native.is_key_pressed(key)
 end},{__index=self.native})
 vans.input=self.proxy
end
function D:on_update(dt)
 self.pulse=false
 local opening=require('street_opening')
 if opening.phase=='Menu' and not self.sent then
  self.sent=true;self.pulse=true
  vans.log('[GlassGameplay] ENTER_AFTER_MENU')
 end
 if not self.ready and opening.phase=='Gameplay' and require('demohall_runtime').can_control_character() then
  self.ready=true
  vans.log('[GlassGameplay] CONTROL_READY actualGameplay=true')
 end
end
function D:on_destroy()
 if vans.input==self.proxy then vans.input=self.native end
end
return{Driver=D}
