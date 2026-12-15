-- Native Editor asset check: authored sequence, then each new line independently.
local Driver = {__fields = {output = {type='string', default=''}}}
local cases = {
    {name='Full', id='6aefba0c-b053-5462-897a-a041d09a44f7', duration=24.05},
    {name='Host03', id='977c6665-33c9-4701-8a68-797283051ff8', duration=11.31},
    {name='Host05', id='0cc78932-4e15-41a6-88ee-63653fa5fbe0', duration=6.26}
}
local lines = {
    {name='Enzo', start=0, finish=6.48, file='scene_00_enzo_face_to_face.wav', guid='c305f536-aa03-5ad6-be5c-46bded1c8e8c'},
    {name='Host03', start=6.48, finish=17.79, file='03_Host.wav', guid='ba4d457d-7a94-51ea-acad-a6f7727fe751'},
    {name='Host05', start=17.79, finish=24.05, file='05_Host.wav', guid='c1343ca9-95d3-527e-a17c-ff9ab64a8cd5'}
}
local function distance(a,b)
    return math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2)
end
function Driver:on_start()
    self.anim = assert(self:get_object():get_anim_comp())
    self.audio = assert(self:get_object():get_audio_comp())
    self.phase, self.index, self.elapsed = 'wait', 1, 0
    self.samples = assert(io.open(self.output, 'w'))
    self.samples:write('case,tick,state,audio,line,lip,bodyClip,voice\n')
    self.metrics, self.bodyMotion = {}, 0
    vans.log('[OfficeDialogue] START three separate line assets')
end
function Driver:on_update(dt)
    if self.done then return end
    self.elapsed = self.elapsed + dt
    local case = cases[self.index]
    if self.phase == 'wait' then
        if self.elapsed < .5 then return end
        if self.index == 1 then self.anim:set_float('RiseSpeed', 1) end
        assert(vans.timeline.play(case.id, true), 'Dialogue Play rejected: '..case.name)
        self.phase, self.elapsed = 'playing', 0
        vans.log('[OfficeDialogue] PLAY '..case.name)
        return
    end
    local state, tick = vans.timeline.state(case.id)
    assert(state and state ~= 'Error', 'Dialogue failed: '..case.name)
    local t = tick/60000
    local upper = assert(self.anim:get_bone_component_position('FACIAL_C_LipUpper'))
    local lower = assert(self.anim:get_bone_component_position('FACIAL_C_LipLower'))
    local pelvis = assert(self.anim:get_bone_component_position('pelvis'))
    self.initialPelvis = self.initialPelvis or pelvis
    self.bodyMotion = math.max(self.bodyMotion, distance(pelvis,self.initialPelvis))
    local lip, playing, voice = distance(upper,lower), self.audio:is_playing(), self.audio:get_file_path()
    local line
    if case.name == 'Full' then
        for _, candidate in ipairs(lines) do
            if t >= candidate.start+.1 and t < candidate.finish-.1 then line=candidate end
        end
    else
        for _, candidate in ipairs(lines) do
            if candidate.name == case.name and t > .1 and t < case.duration-.1 then line=candidate end
        end
    end
    if state == 'Playing' and line then
        assert(playing, 'Voice stopped inside '..case.name..'/'..line.name)
        assert(voice:find(line.file,1,true) or voice:find(line.guid,1,true), 'Wrong independent voice: '..voice)
        local key = case.name..'/'..line.name
        local m = self.metrics[key] or {min=lip,max=lip,count=0}
        m.min, m.max, m.count = math.min(m.min,lip), math.max(m.max,lip), m.count+1
        self.metrics[key] = m
    end
    self.samples:write(string.format('%s,%d,%s,%d,%s,%.9f,%s,%s\n',case.name,tick,state,playing and 1 or 0,line and line.name or '',lip,self.anim:get_primary_clip(),voice))
    if self.phase == 'playing' and state == 'Completed' then
        assert(tick == math.floor(case.duration*60000+.5), 'Unexpected endpoint')
        self.phase, self.elapsed = 'settle', 0
    elseif self.phase == 'settle' and self.elapsed > .2 then
        assert(not playing, 'Dialogue voice survived completion')
        if self.settledLip then assert(math.abs(lip-self.settledLip)<.00001, 'Face did not settle') end
        self.settledLip = lip
        if self.elapsed > .5 then
            vans.log('[OfficeDialogue] COMPLETED '..case.name)
            self.index = self.index+1
            self.settledLip = nil
            if self.index > #cases then
                local count = 0
                for key,m in pairs(self.metrics) do
                    assert(m.count>10 and m.max-m.min>.001, 'No facial motion: '..key)
                    vans.log(string.format('[OfficeDialogue] MOTION %s samples=%d lipRange=%.9f',key,m.count,m.max-m.min))
                    count=count+1
                end
                assert(count==5 and self.bodyMotion>.01, 'Missing independent playback or original body motion')
                self.samples:close()
                self.done=true
                vans.log(string.format('[OfficeDialogue] PASS ordered=Enzo,Host03,Host05 independent=Host03,Host05 duration=24.05 bodyMotion=%.6f',self.bodyMotion))
            else self.phase, self.elapsed = 'wait', 0 end
        end
    end
end
function Driver:on_destroy()
    if self.samples and not self.done then self.samples:close() end
end
return {Driver=Driver}
