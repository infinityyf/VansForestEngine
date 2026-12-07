-- U01 效果制作样例；自动时序用于镜头验收，不代替射击/QTE/供给玩法。
local M = {}
local count = 12
local function smooth(t) t=math.max(0,math.min(1,t));return t*t*(3-2*t) end
local function mix(a,b,w) return {a[1]+(b[1]-a[1])*w,a[2]+(b[2]-a[2])*w,a[3]+(b[3]-a[3])*w} end
local function dormant(i,side,t)
    local u=i/10
    return {u*2.9,side*.22*math.sin(u*math.pi),.10+.025*math.sin(u*8+t*1.7)}
end
local function rise(i,side,t)
    local u=i/10
    if side~=0 then return {.45*math.sin(u*math.pi),-side*.9*u,.12+u*2.3} end
    return {.45*math.sin(u*math.pi)+side*.20*u,.12*math.sin(u*4+t)*u,.12+u*2.8}
end
local function wrap(i,t)
    if i==1 then return {.18,-.20,.28} end
    if i==2 then return {.4,-.27,.6} end
    local angle=-math.pi/2+(i-3)*math.pi/3
    local radius=.18*smooth((t-6.5)/1.5)*(1-smooth((t-11)/.35))
    -- 标准前臂沿模型 Y 轴；一圈多的路径留 4cm 以上中心线间距。
    return {.8+radius*math.cos(angle),-.27+(i-3)*.075,.95+radius*math.sin(angle)}
end
local function collapsed(i,side,t,alive)
    local u=i/10
    local motion=alive and .018*math.sin(t*5+i*.7)*u or 0
    return {u*2.9,side*.45*math.sin(u*math.pi)+.18*math.sin(u*4),.10+motion}
end
local function phase_at(t)
    if t<2 then return "dormant" elseif t<5 then return "rise" elseif t<8 then return "approach"
    elseif t<11 then return "wrap" elseif t<15 then return "root_sever" elseif t<18 then return "reconnect"
    elseif t<20 then return "body_recoil" elseif t<22 then return "invert"
    elseif t<28 then return "residue_alive" else return "main_stopped" end
end
local function make(role,part)
    local C={}
    function C:on_start()
        self.anim=self:get_object():get_anim_comp()
        self.render=self:get_object():get_render_comp()
        self.time=0;self.role=role;self.part=part;self.visible=nil
    end
    function C:on_update(dt)
        self.time=math.min(32,self.time+dt)
        local t=self.time
        self.phase=phase_at(t)
        local sever=t>=11 and t<15
        local visible=part=="whole" and not sever or part~="whole" and sever
        if role~=0 then visible=part=="whole" end
        if visible~=self.visible then self.render:set_enabled(visible);self.visible=visible end
        if not visible then self.anim:set_float("FiberWeight",0);return end
        local riseWeight=smooth((t-2)/3)
        local wrapWeight=role==0 and smooth((t-5)/1.5) or 0
        local collapseWeight=t>=20 and smooth((t-20)/2) or 0
        if sever then collapseWeight=smooth((t-11.35)/.65) end
        if t>=15 and t<18 then
            riseWeight=smooth((t-15)/3);wrapWeight=0
        end
        if t>=18 and t<20 then wrapWeight=0 end
        local points={}
        for i=1,count-3 do
            local p=mix(dormant(i,role,t),rise(i,role,t),riseWeight)
            p=mix(p,wrap(i,t),wrapWeight)
            if self.phase=="body_recoil" then
                p[1]=p[1]-.22*math.sin((t-18)*math.pi)*((i-1)/10)
            end
            local c=collapsed(i,role,t,t<28)
            if sever and part=="distal" then c[2]=c[2]+.6*((i-1)/10) end
            p=mix(p,c,collapseWeight)
            if t>=28 then p=collapsed(i,role,28,false) end
            points[i]=p
        end
        -- 末三点逐渐加大间距来延续路径，避免单个远点拉出三次曲线折返。
        local a,b=points[count-4],points[count-3]
        local dx,dy,dz=b[1]-a[1],b[2]-a[2],b[3]-a[3]
        local length=math.sqrt(dx*dx+dy*dy+dz*dz)
        for j,distance in ipairs({.4,.65,1.0}) do
            b={b[1]+dx/length*distance,b[2]+dy/length*distance,b[3]+dz/length*distance}
            points[count-3+j]=b
        end
        for i,p in ipairs(points) do self.anim:set_vector3("Path"..i,p[1],p[2],p[3]) end
        local twist=t>=20 and -240*smooth((t-20)/2) or 0
        self.anim:set_float("FiberTwist",twist)
        self.anim:set_float("FiberWeight",1)
    end
    return C
end
M.MainFiber=make(0,"whole")
M.RootPiece=make(0,"root")
M.DistalPiece=make(0,"distal")
M.SupportLeft=make(-1,"whole")
M.SupportRight=make(1,"whole")
return M
