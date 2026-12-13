-- 门洞方向、边界、重定位和一次启动/混合；调用正式脚本，不复制触发实现。
local game=false
local playerGuid='actor-a'
local position={x=-.2,y=.025,z=0}
local values={}
local object={is_valid=function()return true end,get_guid=function()return playerGuid end,
 get_transform=function()return{get_position=function()return position end}end}
package.loaded.demohall_runtime={is_game_started=function()return game end}
package.loaded.warehouse_observer={actor=function()return{object=object}end}
local demo=require('office_male_tie_demo')
assert(demo.crossed({x=0,y=.02,z=0},{x=.2,y=.02,z=0}))
assert(not demo.crossed({x=.2,y=.02,z=0},{x=0,y=.02,z=0}))
assert(not demo.crossed({x=0,y=.02,z=1},{x=.2,y=.02,z=1}))
assert(not demo.crossed({x=0,y=1,z=0},{x=.2,y=1,z=0}))
assert(not demo.crossed({x=-4,y=.02,z=0},{x=4,y=.02,z=0}))
local c=setmetatable({entryDoor={get_transform=function()return{inverse_transform_point=function(_,p)return p end}end}}, {__index=demo.Controller})
function c:get_object()return{get_anim_comp=function()return{set_float=function(_,_,v)values[#values+1]=v end}end}end
c:on_start();c:on_update(1/60)
position={x=.2,y=.02,z=0};game=true;c:on_update(1/60)
assert(not c.started,'First spawn inside must not count as crossing')
position={x=-.2,y=.02,z=0};c:on_update(1/60)
playerGuid='actor-b';position={x=.2,y=.02,z=0};c:on_update(1/60)
assert(not c.started,'Actor switching must clear crossing history')
position={x=-.2,y=.02,z=0};c:on_update(1/60)
position={x=.2,y=.02,z=0};c:on_update(0)
assert(c.started and c.weight==0)
for i=1,60 do c:on_update(1/60)end
assert(c.weight==1 and values[#values]==1)
local count=#values;c:on_update(1/60);assert(#values==count)
print('OFFICE_TIE_DEMO_CONTRACT PASS: doorway, lifecycle, one-shot blend')
return{Test={}}
