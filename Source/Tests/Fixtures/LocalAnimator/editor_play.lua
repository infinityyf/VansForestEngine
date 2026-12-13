local M = { LocalAnimatorEditorVerify = {} }
local timeline = '6aefba0c-b053-5462-897a-a041d09a44f7'
local function multiply(a, b)
    return { x=a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
        y=a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
        z=a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,
        w=a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z }
end
local function relative(head, jaw)
    return multiply({x=-head.x,y=-head.y,z=-head.z,w=head.w}, jaw)
end
local function distance(a, b)
    return math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2)
end
function M.LocalAnimatorEditorVerify:on_start()
    self.anim = assert(self:get_object():get_anim_comp(), 'Original animation component missing')
    self.anim:set_float('TieDemoWeight', 1) -- Runtime parameter only; body assets stay untouched.
    self.bodyMotion, self.faceMotion, self.frames = 0, 0, 0
    self.audio = assert(self:get_object():get_audio_comp(), 'Original audio component missing')
    self.loops = 0
    self.phase = 'start'
    vans.log('[LocalAnimatorEditor] START original role, public Timeline API')
end
function M.LocalAnimatorEditorVerify:on_update(dt)
    if self.done then return end
    self.frames = self.frames + 1
    local state, tick = vans.timeline.state(timeline)
    if self.phase == 'start' then
        if not state then return end
        assert(vans.timeline.play(timeline, true), 'Public dialogue Play rejected')
        vans.log(string.format('[LocalAnimatorEditor] PLAY dt=%.9f previousState=%s previousTick=%d', dt, state, tick))
        self.phase = 'playing'
        return
    end
    if self.phase == 'resumed' and state == 'Playing' and self.lastTick and tick < self.lastTick then
        self.loops = self.loops + 1
        vans.log(string.format('[LocalAnimatorEditor] LOOP count=%d tick=%d', self.loops, tick))
    end
    self.lastTick = tick
    if state == 'Playing' and tick > 6000 and tick < 378000 then
        assert(self.audio:is_playing(), 'Looping dialogue voice stopped before its clip endpoint')
    end
    local pelvis = self.anim:get_bone_component_position('pelvis')
    local head = self.anim:get_bone_component_transform('head')
    local jaw = self.anim:get_bone_component_transform('FACIAL_C_Jaw')
    if pelvis and head and jaw then
        local q = relative(head.rotation, jaw.rotation)
        if not self.initialPelvis then self.initialPelvis, self.initialFace = pelvis, q end
        self.bodyMotion = math.max(self.bodyMotion, distance(pelvis, self.initialPelvis))
        local dot = q.x*self.initialFace.x+q.y*self.initialFace.y+q.z*self.initialFace.z+q.w*self.initialFace.w
        self.faceMotion = math.max(self.faceMotion, 1-math.min(1, math.abs(dot)))
        if self.phase == 'paused' then
            local held = q.x*self.heldFace.x+q.y*self.heldFace.y+q.z*self.heldFace.z+q.w*self.heldFace.w
            assert(1-math.min(1, math.abs(held)) < 0.00001, 'Body playback changed paused face rotation')
        end
    end
    if self.phase == 'playing' and tick >= 120000 then
        vans.log(string.format('[LocalAnimatorEditor] PAUSE dt=%.9f state=%s tick=%d', dt, state, tick))
        assert(vans.timeline.pause(timeline), 'Public dialogue Pause rejected')
        assert(vans.timeline.seek(timeline, 300000), 'Public dialogue Seek rejected')
        self.phase, self.pauseFrames = 'samplePause', 0
    elseif self.phase == 'samplePause' and head and jaw then
        self.heldFace = relative(head.rotation, jaw.rotation)
        self.phase = 'paused'
    elseif self.phase == 'paused' then
        self.pauseFrames = self.pauseFrames + 1
        assert(state == 'Paused' and tick == 300000, 'Timeline did not hold the requested tick')
        if self.pauseFrames >= 3 then
            assert(vans.timeline.resume(timeline), 'Public dialogue Resume rejected')
            self.phase = 'resumed'
        end
    elseif self.phase == 'resumed' and self.loops >= 3 then
        assert(self.bodyMotion > 0.001 and self.faceMotion > 0.00001,
            'Editor body and independent face did not both move')
        assert(vans.timeline.stop(timeline), 'Public dialogue Stop rejected')
        assert(vans.timeline.play(timeline, true), 'Dialogue replay after Stop rejected')
        self.done = true
        vans.log(string.format('[LocalAnimatorEditor] PASS frames=%d bodyMotion=%.9f faceRelativeRotationChange=%.9f pauseSeekResumeStop=true authoredLoops=3',
            self.frames, self.bodyMotion, self.faceMotion))
    end
end
return M
