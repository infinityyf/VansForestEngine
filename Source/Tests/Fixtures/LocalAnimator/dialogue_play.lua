-- Only installed in the isolated Editor test project. Each case has an independent clock.
local cases = require('_dialogue_cases')
local Driver = {__fields={output={type='string', default=''}}}
local function gap(a,b)
    return math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2)
end
function Driver:on_start()
    self.anim=assert(self:get_object():get_anim_comp())
    self.audio=assert(self:get_object():get_audio_comp())
    self.index,self.elapsed,self.phase=1,0,'ready'
    self.file=assert(io.open(self.output,'w'))
    self.file:write('case,tick,state,playing,lipMeters,voice\n')
end
function Driver:on_update(dt)
    local case=cases[self.index]
    if not case then return end
    self.elapsed=self.elapsed+dt
    local state,tick=vans.timeline.state(case.id)
    -- A cold shader cache can stall the first submitted Play frame for many seconds.
    if self.phase=='ready' and dt>.1 then self.elapsed=0 end
    if self.phase=='ready' and self.elapsed<.5 then return end
    local upper=assert(self.anim:get_bone_component_position(case.upper))
    local lower=assert(self.anim:get_bone_component_position(case.lower))
    local lip=gap(upper,lower)
    if self.phase=='ready' then
        assert(not self.audio:is_playing(),'The dialogue component is already busy')
        self.neutral=lip
        assert(vans.timeline.play(case.id,true),'Dialogue play rejected')
        self.phase='playing'
        return
    end
    assert(state and state~='Error','Dialogue failed')
    local playing,voice=self.audio:is_playing(),self.audio:get_file_path()
    self.file:write(string.format('%d,%d,%s,%d,%.9f,%s\n',self.index,tick,state,playing and 1 or 0,lip,voice))
    if state=='Playing' then
        for _,line in ipairs(case.lines) do
            if tick>=line.start+line.margin and tick<line.finish-line.margin then
                assert(playing and (voice:find(line.wav,1,true) or voice:find(line.guid,1,true)),
                    'Wrong or inactive voice '..voice..' expected '..line.wav)
                line.count=(line.count or 0)+1
                line.lo=math.min(line.lo or lip,lip)
                line.hi=math.max(line.hi or lip,lip)
            end
        end
    elseif state=='Completed' and self.phase=='playing' then
        assert(tick==case.finish,'Unexpected endpoint')
        self.phase,self.elapsed='settle',0
    elseif self.phase=='settle' and self.elapsed>.3 then
        assert(not playing and math.abs(lip-self.neutral)<.0001,'Voice or facial pose survived completion')
        for _,line in ipairs(case.lines) do
            assert(line.count and line.count>1,'Not enough samples for '..line.wav)
            local delta=line.hi-line.lo
            assert((line.face and delta>case.motion) or (not line.face and delta<.0001),
                'Unexpected mouth motion '..line.wav..' '..delta)
            vans.log(string.format('[FaceTake] %s samples=%d lipRange=%.8f',line.wav,line.count,delta))
        end
        self.index,self.elapsed,self.phase=self.index+1,0,'ready'
        if not cases[self.index] then
            self.file:close()
            self.file=nil
            vans.log('[FaceTake] PASS')
        end
    end
end
function Driver:on_destroy()
    if self.file then self.file:close() end
end
return {Driver=Driver}
