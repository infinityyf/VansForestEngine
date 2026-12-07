-- Run with project Scripts on package.path. Geometry probes exercise the actual solver.
local obstruction=require('camera_obstruction')
local p={x=0,y=1.5,z=0}
local right,back={x=1,y=0,z=0},{x=0,y=0,z=1}
local wall,other,torso=false,false,false
local function sweep(q)
 local d=q.direction.x
 local x=d>0 and wall and .29 or d<0 and other and -.29
 if not x or math.abs(d)<1e-6 then return end
 local t=(x-q.origin.x)/d
 if t>=0 and t<=q.distance then return{distance=t,normal={x=d>0 and -1 or 1,y=0,z=0}}end
end
local query={sweep_sphere=sweep,raycast=function(q)
 if torso and q.origin.x>.3 and q.direction.y<0 then return{distance=.2}end
end}
local s
local function step(n,hold,enabled)
 for i=1,n do
  local pos=assert(obstruction.solve(s,query,p,p,right,back,.85,2.2,7,1/60,enabled~=false,hold))
  assert(not s.unresolved and s.queries<=16)
  assert(not wall or pos.x<=.291)
  assert(not other or pos.x>=-.291)
 end
end
s=obstruction.new();wall=true;step(10);assert((s.sideChanges or 0)==0)
step(90,true);assert((s.sideChanges or 0)==0)
step(90);assert(s.sideChanges==1 and s.sideWeight==-1)
wall=false;step(120,true);assert(s.sideWeight==-1)
step(25);assert(s.sideWeight==-1)
step(100);assert(s.sideChanges==2 and s.sideWeight==1)
s=obstruction.new();wall=true;other=true;step(100);assert(not s.sideChanges)
s=obstruction.new();other=false;step(100,false,false);assert(not s.sideChanges)
s=obstruction.new();wall=false;torso=true;step(100);assert(s.sideChanges==1)
torso=false;step(100,false,false);assert(s.sideWeight==1)
print('PASS brief obstruction, aim hold, sustained compression, return delay, bilateral block, scope, torso ray and query budget')
