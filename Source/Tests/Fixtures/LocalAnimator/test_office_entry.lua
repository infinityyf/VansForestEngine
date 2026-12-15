-- 从 LightGoesOn 项目根运行，用原脚本验证过门方向、换人、传送和一次性启动。
package.path = 'Scripts/?.lua;' .. package.path
local running, guid, position = false, 'a', nil
local actor = {object = {
    is_valid = function() return true end,
    get_guid = function() return guid end,
    get_transform = function() return {get_position = function() return position end} end
}}
package.loaded.demohall_runtime = {is_game_started = function() return running end}
package.loaded.warehouse_observer = {actor = function() return actor end}
local controller = require('office_male_entry').Controller
local speed, starts, changes = nil, 0, 0
local animation = {set_float = function(_, key, value)
    assert(key == 'RiseSpeed')
    speed, changes = value, changes+1
end}
local door = {get_transform = function()
    return {inverse_transform_point = function(_, point) return point end}
end}
local role = setmetatable({
    entryDoor = door, dialogueTimeline = 'dialogue',
    get_object = function() return {get_anim_comp = function() return animation end} end
}, {__index = controller})
vans = {log = function() end, timeline = {play = function(id, restart)
    assert(id == 'dialogue' and restart and speed == 1)
    starts = starts+1
    return true
end}}
local function step(x, z, y)
    position = {x=x, y=y or .025, z=z or 0}
    role:on_update(1/60)
end
role:on_start()
step(0)
running = true
step(.2)
step(0)
guid = 'b'
step(.2)
step(-2)
step(2)
step(0, .8)
step(.2, .8)
step(0, 0, 1)
step(.2, 0, 1)
assert(starts == 0 and changes == 1 and speed == 0)
step(.1)
step(.16)
assert(starts == 1 and changes == 2 and speed == 1)
step(0)
step(.3)
assert(starts == 1 and changes == 2)
role:on_start()
step(.2)
assert(starts == 1 and speed == 0)
step(0)
step(.2)
assert(starts == 2 and speed == 1)
print('OFFICE_ENTRY_PASS direction, aperture, actor, teleport, single activation, restart')
