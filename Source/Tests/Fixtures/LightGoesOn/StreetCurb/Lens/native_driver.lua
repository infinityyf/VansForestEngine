-- Native lens inspection only. Actor and follow-camera position remain ordinary.
local base=dofile('D:/WorkSpace/ForestEngine/ForestEngine/ForestEngine/Source/Tests/Fixtures/LightGoesOn/StreetCurb/native_driver.lua')
local D=base.Driver
local start,update,nextStep,destroy=D.on_start,D.update,D.next,D.on_destroy
function D:on_start()start(self);self:log('INSPECTION_ONLY','Temporary 12-degree lens, not normal gameplay FOV')end
function D:update(dt)
 local a=self.route and self.route[self.i or 0]
 if a and a.fov and self.cam and not self.inspectionOldFov then
  self.inspectionOldFov=self.cam:get_fov();self.cam:set_fov(a.fov);self:log('INSPECTION_LENS','temporary='..a.fov..' original='..self.inspectionOldFov)
 end
 return update(self,dt)
end
function D:next()
 if self.inspectionOldFov then self.cam:set_fov(self.inspectionOldFov);self:log('RESTORED_LENS','fov='..self.cam:get_fov());self.inspectionOldFov=nil end
 return nextStep(self)
end
function D:on_destroy()
 if self.inspectionOldFov and self.cam then self.cam:set_fov(self.inspectionOldFov)end
 return destroy(self)
end
return base
