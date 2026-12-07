-- 独立测试项目：定长显露、摆动、多圈扭转、解扭和收回。
local M = {}
M.FiberDemo = {}
function M.FiberDemo:on_start()
    self.anim = self:get_object():get_anim_comp()
    self.time = 0
end
function M.FiberDemo:on_update(dt)
    if not self.anim then return end
    self.time = self.time + dt
    local t = self.time % 14
    local grow = t < 3 and t / 3 or (t > 11 and (14 - t) / 3 or 1)
    grow = grow * grow * (3 - 2 * grow)
    local hidden = {{0,0,.27},{.40,0,.30},{1.5,0,.27},{4,0,.27}}
    local extended = {{0,0,.27},{.1,0,.85},{-.18,0,1.6},{.1,0,3.15}}
    for i = 1, 4 do
        local a, b = hidden[i], extended[i]
        local sway = i > 1 and .06 * math.sin(t * 1.5 + i) * grow or 0
        self.anim:set_vector3("FiberPoint"..i, a[1]+(b[1]-a[1])*grow+sway,
            a[2]+(b[2]-a[2])*grow, a[3]+(b[3]-a[3])*grow)
    end
    local twist = t > 5 and t < 8 and (t-5)/3*720 or (t >= 8 and t < 11 and (11-t)/3*720 or 0)
    self.anim:set_float("FiberTwist", twist)
    self.anim:set_float("FiberWeight", 1)
end
return M
