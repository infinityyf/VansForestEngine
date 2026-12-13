-- Test only: exercise real PhysX hinges without player movement or door pose writes.
local D={__fields={office={type='entity'},warehouse={type='entity'}}}
local function sub(a,b)return{x=a.x-b.x,y=a.y-b.y,z=a.z-b.z}end
local function length(p)return math.sqrt(p.x*p.x+p.y*p.y+p.z*p.z)end
local function angle(e)local q=e:get_local_rotation();return(math.deg(2*math.atan(q.y,q.w))+180)%360-180 end
local function point(e,x,y,z)return e:get_transform():transform_point({x=x,y=y,z=z})end
function D:on_start()
    self.age=0;self.nextImpulse=.8;self.doors={}
    for _,entry in ipairs({{'office',self.office},{'warehouse',self.warehouse}})do
        local e=assert(entry[2],entry[1]..' door missing')
        table.insert(self.doors,{name=entry[1],object=e,body=assert(e:get_physics_comp()),pivot=point(e,0,0,0),low=0,high=0,drift=0})
    end
    vans.log('[YardDoorProbe] START noPlayerMovement=true noPoseWrites=true')
end
function D:on_update(dt)
    if self.done then return end
    self.age=self.age+dt
    if self.age<.8 then return end
    for _,d in ipairs(self.doors)do
        assert(d.body:has_runtime_body(),d.name..' runtime body missing')
        local a=angle(d.object);d.low=math.min(d.low,a);d.high=math.max(d.high,a)
        d.drift=math.max(d.drift,length(sub(point(d.object,0,0,0),d.pivot)))
    end
    if self.age<=7.2 and self.age>=self.nextImpulse then
        self.nextImpulse=self.age+.10
        local sign=self.age<3.2 and -1 or 1
        for _,d in ipairs(self.doors)do
            local pivot=point(d.object,0,0,0);local n=sub(point(d.object,0,0,1),pivot)
            local force={x=sign*6*n.x,y=sign*6*n.y,z=sign*6*n.z}
            assert(d.body:apply_impulse_at_position(force,point(d.object,1.2,0,0),2.5),d.name..' real impulse rejected')
        end
    end
    if self.age>=7.5 then
        for _,d in ipairs(self.doors)do
            local detail=('%s min=%.3f max=%.3f pivotDrift=%.6f'):format(d.name,d.low,d.high,d.drift)
            vans.log('[YardDoorProbe] RESULT '..detail)
            assert(d.low< -70 and d.high>70 and math.max(math.abs(d.low),math.abs(d.high))<100 and d.drift<.02,detail)
            vans.log('[YardDoorProbe] PASS '..detail)
        end
        self.done=true;vans.log('[YardDoorProbe] DONE bothHinges=true')
    end
end
return{Driver=D}
