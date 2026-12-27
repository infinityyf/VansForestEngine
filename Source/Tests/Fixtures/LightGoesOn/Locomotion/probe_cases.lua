local w={W=true}
local a={W=true,LEFT_ALT=true}
local r={W=true,LEFT_SHIFT=true}
local function reset(s,x,y,z)
 s.yaw=-99
 s.cct:set_position({x=x or 38.64,y=(y or 0)+.9215,z=z or 12.06})
 s.cct:initialize_contact_state(true)
 s.cct:seed_motion_velocity({x=0,y=0,z=0})
end
local function origin(s) reset(s) end
local function start(s) reset(s,38.64,12,42) end
return {
 {'settle',.8,{}},{'jog',2.45,w},{'jogstop',1.8,{}},
 {'re1',.6,{},origin},{'alt',2.15,a},{'altup',1.75,{}},
 {'re2',.6,{},origin},{'shift',1.86,r},{'holdshift',2.55,{LEFT_SHIFT=true}},
 {'re3',.6,{},origin},{'shift2',1.86,r},{'shiftup',1.8,{}},
 {'re4',.6,{},origin},{'fwd',1.65,w},{'right',.43,{D=true}},{'rightstop',1.8,{}},
 {'re5',.6,{},origin},{'fwd2',1.85,w},{'reverse',1.35,{S=true}},{'revstop',1.8,{}},
 {'re6',.6,{},origin},{'tap',.13,w},{'tapstop',1.8,{}},
 {'re7',.6,{},start},{'rampwalk',5.3,a},{'rampstop',1.9,{LEFT_ALT=true}},
 {'re8',.6,{},start},{'rampjog',2.9,w},{'rampjogstop',1.85,{}},
 {'re9',.6,{},origin},{'jog2',2.14,w},{'jogstop2',1.8,{}},
 {'re10',.6,{},origin},{'walk',2.15,a},{'keepalt',1.8,{LEFT_ALT=true}},
 {'re11',.6,{},origin},{'jog3',1.55,w},{'jump',.1,{W=true,SPACE=true}},{'land',1.2,w},{'landstop',1.6,{}},
 {'re12',.6,{},origin},{'fast',1.5,r},{'revsprint',1.45,{S=true,LEFT_SHIFT=true}},{'endfast',2.2,{}},
 {'re13',.6,{},origin},{'dashlead',1.6,r},{'shiftfirst',.03,w},{'stopdashlead',2,{}},
 {'re14',.6,{},origin},{'walklead',1.9,a},{'altfirst',.03,w},{'stopwalklead',1.6,{}},
 {'re15',.6,{},origin},{'runagain',1.6,w},{'backtap',.16,{S=true}},{'recover',1.3,w},{'runagainstop',1.5,{}},
 {'re16',.6,{},origin},{'fromrest',1.2, {S=true}},{'reststop',1.7,{}}
}
