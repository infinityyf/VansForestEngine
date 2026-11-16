-- 独立移动样例：角色已有 NavigationAgent 和 CCT；goal_x/y/z 为世界米。
-- 没有 on_update，导航负责 steering，脚本只消费自己的 completion 通知。
return {
    on_enable = function(self)
        local nav = vans.navigation
        self.last_result = 'none'
        self.subscription = assert(nav.subscribe(self:get_object(), function(event)
            if event.kind == 'completion' then self.last_result = event.result end
        end))
        self.request = assert(nav.request_move(self:get_object(),
            {x=self.goal_x or 0, y=self.goal_y or 0, z=assert(self.goal_z)},
            {arrival_radius=.45, height_tolerance=.5}))
    end,
    on_disable = function(self)
        if self.subscription then vans.navigation.unsubscribe(self.subscription) end
        self.subscription = nil
    end
}
