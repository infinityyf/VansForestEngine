local M={GpuProbe={}}
function M.GpuProbe:on_start()
    vans.log('GPU_PROBE start')
end
local function transform(x,y,scale)
    return {scale,0,0,0, 0,scale,0,0, 0,0,scale,0, x,y,0,1}
end
local function objects(self)
    local m=assert(graphics.shared(self.green))
    if self.skin then
        local skin=assert(graphics.shared(self.skin))
        local item=transform(-2.45,0,.4)
        item[1],item[11]=-.4,-.4
        assert(graphics.draw{mesh=self.mesh,material=skin,transform=item})
    end
    if not self.drawValidated then
        self.drawValidated=true
        assert(not vans.project_render_pass.submit_instances)
        assert(not graphics.draw{mesh=self.mesh,material=m,target=1,transform=transform(0,0,1)})
        assert(not graphics.draw{mesh=self.mesh,material=m,passId='gbuffer',transform=transform(0,0,1)})
        assert(not graphics.draw{mesh=self.mesh,material=m,mode='instanced',instances={}})
        assert(not graphics.draw{mesh=self.mesh,submesh=123,material=m,transform=transform(0,0,1)})
        assert(not graphics.draw{mesh=self.mesh,material=m,mode='instanced',instances={transform(0,0,.5),transform(0,0,0)}})
        assert(graphics.can_draw{mesh=self.mesh,material=m})
        vans.log('DRAW_PROBE reject and availability passed')
    end
    assert(graphics.draw{mesh=self.mesh,material=m,mode='single',transform=transform(2.45,1.32,.20)})
    for _,y in ipairs({.66,0}) do
        assert(graphics.draw{mesh=self.mesh,material=m,transform=transform(2.45,y,.20)})
    end
    assert(graphics.draw{mesh=self.mesh,material=m,mode='instanced',instances={transform(2.45,-.66,.20),transform(2.45,-1.32,.20),transform(200,1,.20)}})
end
function M.GpuProbe:on_update(dt)
    if self.green and (self.repeatDraw or not self.started) then objects(self) end
    if self.coverageTest ~= nil then
        self.frame = (self.frame or 0) + 1
        if self.frame == 8 then
            local m=assert(graphics.shared(self.green))
            assert(m:get('alphaTest')==false)
            assert(m:edit{alphaTest=self.coverageTest, alphaCutoff=0.5})
            assert(graphics.shared(self.green):get('alphaTest')==self.coverageTest)
            vans.log('COVERAGE_PROBE frame=8 alphaTest='..tostring(self.coverageTest))
        end
    end
    if self.started then
        if self.done or not self.last then return end
        local ready, data, info = self.last:poll()
        assert(ready ~= nil, data)
        if not ready then return end
        self.done=true
        local a,first,meta=self.middle:poll()
        local b,buf=self.buf:poll()
        assert(a and b and #first==16 and #data==16 and #buf==4)
        local x,t,i,j=string.unpack('<ffff',first)
        local y=string.unpack('<f',data)
        local z=string.unpack('<f',buf)
        vans.log(string.format('GPU_PROBE versions %.5f %.5f buffer %.5f time %.5f xy %d %d pitch %d',x,y,z,t,i,j,info.row_pitch))
        assert(math.abs(x-0.2)<0.0001 and math.abs(y-0.8)<0.0001 and math.abs(z-3.2)<0.0001 and t==1.25 and i==12 and j==6)
        assert(info.row_pitch==16 and meta.format=='rgba32f')
        vans.log('GPU_PROBE passed')
        return
    end
    self.started=true
    local kernel=assert(gpu.compute(self.wave))
    local x,y,z=kernel:get_thread_group_sizes()
    vans.log(string.format('GPU_PROBE groups %d %d %d fields %d',x,y,z,#kernel:fields()))
    assert(x==8 and y==8 and z==1)
    local rt=assert(gpu.texture2d(13,7,'rgba32f',{sampled=true,storage=true,readback=true,semantic='linear'}))
    local buffer=assert(gpu.buffer(52,{storage=true,readback=true}))
    assert(not gpu.readback_async(rt))
    assert(kernel:set_texture('OutNormal',rt))
    assert(kernel:set_buffer('Result',buffer))
    assert(kernel:set_float('Time',1.25))
    assert(not kernel:dispatch(2,1,1))
    assert(kernel:set_float('Strength',0.2))
    assert(not kernel:dispatch(0,1,1))
    assert(kernel:dispatch(2,1,1))
    if self.green then
        local red=assert(graphics.shared(self.red))
        local green=assert(graphics.shared(self.green))
        local redOld,greenOld=red:get('Wetness'),green:get('Wetness')
        vans.log(string.format('GPU_PROBE material start %.4f %.4f',redOld,greenOld))
        assert(not green:edit{Wetness=0.75, roughness=21.5})
        assert(green:get('Wetness')==greenOld)
        assert(not green:set_texture('NormalMap',rt))
        assert(green:edit{Wetness=0.75, Detail=rt, alphaTest=false})
        local alias=assert(graphics.shared(self.green))
        assert(alias:get('Wetness')==0.75 and red:get('Wetness')==redOld)
        assert(alias:reset('Detail'))
        assert(green:reset('Wetness'))
        assert(alias:get('Wetness')==greenOld)
        assert(alias:set_texture('Detail',rt))
        assert(alias:set_float('Wetness',0.0))
        assert(green:get('Wetness')==0)
        vans.log('GPU_PROBE material shared reset and atomic rejection passed')
    end
    local rect={x=12,y=6,width=1,height=1}
    self.middle=assert(gpu.readback_async(rt,rect))
    assert(not gpu.readback_async(rt,{x=13}))
    self.buf=assert(gpu.readback_async(buffer,{offset=12,size=4}))
    assert(kernel:set_float('Strength',0.8))
    assert(kernel:dispatch(2,1,1))
    local filter=assert(gpu.compute(self.filter,'Filter'))
    local output=assert(gpu.texture2d(13,7,'rgba32f',{storage=true,readback=true}))
    assert(filter:set_texture('Source',rt))
    assert(filter:set_texture('RawSource',rt))
    assert(filter:set_texture('Target',rt))
    assert(not filter:dispatch(2,1,1))
    assert(filter:set_texture('Target',output))
    assert(filter:dispatch(2,1,1))
    self.last=assert(gpu.readback_async(output,rect))
end
return M
