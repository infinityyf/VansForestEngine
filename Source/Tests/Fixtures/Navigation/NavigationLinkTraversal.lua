-- 独立导航动作样例：link 为 Script serializedFields 的 SceneEntity 引用。
-- goal_x/goal_y/goal_z 是世界米；动作参数只属于脚本，不进入 NavigationLink schema。
-- 角色使用既有 Capsule locomotion；脚本只提交 motion intent，不写 Transform/位置。
return {
    on_enable = function(self)
        local nav = vans.navigation
        self.cct = assert(self:get_object():get_cct_comp())
        self.phase = 'idle'
        self.last_result = 'none'
        self.subscription = assert(nav.subscribe(self:get_object(), function(event)
            assert(event.request_owner)
            if event.kind == 'completion' then
                self.last_result = event.result
                return
            end
            self.phase = event.phase
            if event.phase == 'traversal_requested' then
                -- 通知属于发出时的事实；当前请求可能已取消、停用或被资源替换。
                -- native 准入决定是否取得控制，拒绝原因保留供脚本诊断。
                local accepted, diagnostic = nav.begin_traversal(event.traversal)
                self.last_action_error = diagnostic
                if not accepted then
                    self.action = nil
                    return
                end
                self.action = event
                self.jump_pending = true
                self.airborne_seen = false
                self.previous_position = nil
            elseif event.phase == 'completed' or event.phase == 'aborted' then
                self.action = nil
            end
        end, {links = {assert(self.link)}, maximum_traversal_seconds = self.maximum_seconds or 8}))
        local denied, reason = self.cct:set_motion_intent({x=0,y=0,z=1}, 6, 0)
        assert(denied == nil and reason == 'NavigationAgent owns this motor; use vans.navigation')
        self.request = assert(nav.request_move(self:get_object(),
            {x=self.goal_x or 0, y=self.goal_y or 0, z=assert(self.goal_z)},
            {arrival_radius=.45, height_tolerance=.5}))
    end,
    on_update = function(self, dt)
        local action = self.action
        if not action then return end
        local position = self:get_object():get_transform():get_position()
        local dx, dz = action.exit.x-position.x, action.exit.z-position.z
        local distance = math.sqrt(dx*dx+dz*dz)
        local previous = self.previous_position
        local speed = previous and dt > 0 and math.sqrt(
            (position.x-previous.x)^2 + (position.z-previous.z)^2)/dt or math.huge
        self.previous_position = position
        local grounded = self.cct:is_grounded()
        self.airborne_seen = self.airborne_seen or not grounded
        if self.airborne_seen and grounded and distance <= action.radius_meters*.4 then
            self.cct:set_motion_intent({x=0,y=0,z=0}, 0, 0)
            if speed < .05 then
                assert(vans.navigation.complete_traversal(action.traversal))
                self.action = nil
            end
            return
        end
        local yaw = math.deg(math.atan(dx,dz))
        local desired_speed = self.airborne_seen and grounded and math.min(2,distance*2) or math.min(6,distance*5)
        self.cct:set_motion_intent({x=0,y=0,z=1}, desired_speed, yaw, yaw,
            self.jump_pending, self.jump_speed or 7, self.gravity or 16)
        self.jump_pending = false
    end,
    on_disable = function(self)
        if self.subscription then vans.navigation.unsubscribe(self.subscription) end
        self.subscription, self.action = nil, nil
    end
}
