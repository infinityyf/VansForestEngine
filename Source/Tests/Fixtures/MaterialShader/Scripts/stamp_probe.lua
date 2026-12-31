local M={StampProbe={}}
local pass='surface.interaction'
local function stamp(x,kind)
    return kind=='tire' and {
        kind='tire',transform={10,0,0,0, 0,1,0,0, 0,0,12,0, x,0,-10,1},
        depth=.026,phaseStart=2,phaseEnd=0,load=1.2
    } or {
        kind='foot',transform={-10,0,0,0, 0,1,0,0, 0,0,12,0, x,0,-10,1},
        depth=.012
    }
end
local function send(self,group)
    return graphics.draw{mesh=self.mesh,material=self.shared,mode='instanced',instances=group}
end
local function many(n)
    local a={}
    for i=1,n do a[i]=stamp(200+i) end
    return a
end
local function capture(self)
    return assert(gpu.readback_async(self.rt))
end
local function receive(ticket,size)
    local ok,data,info=ticket:poll()
    assert(ok~=nil,data)
    if not ok then return end
    assert(#data==128*128*size and info.row_pitch==128*size)
    return data
end
function M.StampProbe:on_update()
    if self.done then return end
    self.tick=(self.tick or 0)+1
    local t=self.tick
    local api=vans.project_render_pass
    if t==1 then
        self.shared=assert(graphics.shared(self.material))
        assert(not gpu.output('internal:gbuffer'))
        assert(not api.submit_instances)
        assert(graphics.can_draw{mesh=self.mesh,material=self.shared})
        assert(not send(self,many(257)))
        assert(not send(self,{{transform=stamp(0).transform}}))
        assert(not send(self,{}))
        assert(send(self,{stamp(0,'tire')}))
        assert(send(self,many(255)))
        assert(not send(self,{stamp(-14)}))
        vans.log('STAMP_PROBE 257 rejected, 1+255 accepted, overflow rejected')
    elseif t==5 then
        self.rt=assert(gpu.output(assert(api.get_output_resource(pass,'albedo'))))
        assert(not gpu.readback_async(self.rt,{x=128}))
        self.first=capture(self)
        assert(api.set_enabled(pass,false))
        assert(not send(self,{stamp(12)}))
    elseif t==8 then
        self.retained=capture(self)
        assert(api.set_enabled(pass,true))
        assert(send(self,{stamp(-14)}))
    elseif t==12 then
        self.final=capture(self)
        self.height=assert(gpu.readback_async(assert(gpu.output(api.get_output_resource(pass,'height')))))
        self.normal=assert(gpu.readback_async(assert(gpu.output(api.get_output_resource(pass,'normal')))))
        assert(send(self,many(256)))
        assert(not send(self,many(1)))
    elseif t>=15 and self.final then
        local n=receive(self.normal,8)
        if not n then return end
        local a,b,c,h=receive(self.first,4),receive(self.retained,4),receive(self.final,4),receive(self.height,8)
        assert(a==b and b~=c and h~=n)
        local tire,shoe=0,0
        for i=0,128*128-1 do
            if a:byte(4*i+4)>0 then
                tire=tire+1
                assert(a:sub(4*i+1,4*i+4)==c:sub(4*i+1,4*i+4) and i%128>48 and i%128<80)
            elseif c:byte(4*i+4)>0 then
                shoe=shoe+1
                assert(i%128<48)
            end
        end
        assert(tire>1 and shoe>1)
        vans.log(string.format('STAMP_PROBE passed tire=%d shoe=%d, history byte-identical when disabled, 3 MRT readbacks',tire,shoe))
        self.done=true
    end
end
return M
