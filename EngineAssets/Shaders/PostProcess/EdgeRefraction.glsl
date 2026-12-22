#ifndef VANS_EDGE_REFRACTION
#define VANS_EDGE_REFRACTION
#include "../Common/RefractionMask.glsl"
// 原生分辨率的可见表面标记。屏幕外不产生虚构边界，深度由同一帧的可见层提供。
layout(set=1,binding=7) uniform sampler2D normalInput;

float RefractionTag(vec2 uv)
{
    ivec2 size=textureSize(normalInput,0);
    return texelFetch(normalInput,clamp(ivec2(uv*size),ivec2(0),size-1),0).a;
}
bool RefractiveAt(vec2 uv)
{
    return IsRefractive(RefractionTag(uv));
}
float VisibleDepth(vec2 uv)
{
    ivec2 size=textureSize(depthInput,0);
    return LinearDepth(texelFetch(depthInput,clamp(ivec2(uv*size),ivec2(0),size-1),0).r);
}
vec2 FlowHash(vec2 p)
{
    vec3 q=fract(p.xyx*vec3(0.1031,0.1030,0.0973));
    q+=dot(q,q.yzx+33.33);
    return fract((q.xx+q.yz)*q.zy)*2.0-1.0;
}
vec2 FlowNoise(vec2 p)
{
    vec2 i=floor(p), f=fract(p);
    f=f*f*(3.0-2.0*f);
    return mix(mix(FlowHash(i),FlowHash(i+vec2(1,0)),f.x),
               mix(FlowHash(i+vec2(0,1)),FlowHash(i+1.0),f.x),f.y);
}
vec3 RefractedSample(vec2 uv, float layer, vec3 base)
{
    vec2 p=ColorUV(uv);
    // 折射射线不可把前景桌沿、玩家、门框的颜色拖进后方。
    float gap=layer-VisibleDepth(p);
    float occlusion=gap>.012 && !RefractiveAt(p) ? smoothstep(.012,.055,gap) : 0.0;
    return mix(textureLod(colorInput,p,0).rgb,base,occlusion);
}

// 宽行错位、窄行串色和细扫描纹使用独立采样时钟。抖动在两次采样之间保持。
vec3 SignalGlitch(vec2 uv, float t, float mask, vec2 scale, inout vec2 m, inout vec2 split)
{
    float burst=smoothstep(-.32,.69,FlowNoise(vec2(t*2.18,9.13)).x);
    float line=uv.y*900.0;
    float tick=floor(t*3.7);
    vec2 wide=FlowHash(vec2(floor(line/31.0+tick*.319),tick));
    tick=floor(t*10.7);
    vec2 narrow=FlowHash(vec2(floor(line/7.6+tick*.177),tick+31.1));
    vec2 fine=FlowHash(vec2(floor(line*.63),floor(t*26.3)));
    float block=smoothstep(.60,.78,wide.x)*(.17+.83*burst);
    float band=smoothstep(.64,.83,narrow.x)*(.49+.51*burst);
    float streak=smoothstep(.86,.97,fine.x);
    float shift=block*(.33*sign(wide.y)+.34*wide.y)+band*.44*narrow.y+streak*.11*fine.y;
    m.x+=scale.x*mask*(shift+.011*fine.y);
    split.x+=scale.x*mask*(block*.185+band*.16+streak*.064)*sign(shift);
    vec3 gain=vec3(1.0);
    gain+=vec3(.26,-.1,-.26)*(wide.y*block+narrow.y*band);
    gain-=vec3(.03+.044*cos(line*2.35)+.13*streak+.11*band+.06*block);
    return mix(vec3(1),gain,mask);
}

// 沿邻域法向求到可见边缘的距离，门内为正。用连续距离驱动衰减，
// 让窄门框、斜视和运动中的门扇不随离散取样环出现台阶。
float FeatherDistance(vec2 uv, vec2 outward, bool inside, float coverage)
{
    float signIn=inside ? 1.0 : -1.0;
    if (coverage<=.001) return signIn;
    vec2 ray=outward*signIn;
    float lo=0.0, hi=.86;
    if ((RefractionTag(uv+ray*hi)==FEATHERED_GLITCH_TAG)==inside)
        return signIn*(1.0-sqrt(min(1.0,coverage)));
    for (int i=0;i<6;++i)
    {
        float d=(lo+hi)*.5;
        if ((RefractionTag(uv+ray*d)==FEATHERED_GLITCH_TAG)==inside) lo=d;
        else hi=d;
    }
    return signIn*(lo+hi)*.5;
}

vec3 EdgeRefraction(vec2 uv, vec3 base)
{
    if (uPP.m_RefractionFocalScale<=0.0 ||
        any(lessThan(uv,vec2(uPP.m_RefractionLeft,uPP.m_RefractionTop))) ||
        any(greaterThan(uv,vec2(uPP.m_RefractionRight,uPP.m_RefractionBottom)))) return base;

    vec2 size=vec2(textureSize(colorInput,0));
    vec2 aspect=vec2(size.y/size.x,1.0);
    float tagAtCenter=RefractionTag(uv);
    bool inside=IsRefractive(tagAtCenter);
    float sourceTag=tagAtCenter;
    float centerZ=VisibleDepth(uv);
    float z=inside ? centerZ : 1e7;
    float focal=uPP.m_RefractionFocalScale;
    const float limit=.093;
    // 先在不同尺度找可见角色，避免用远处墙面的深度估算扰动宽度。
    const vec2 directions[8]=vec2[8](vec2(1,0),vec2(.7071,.7071),vec2(0,1),vec2(-.7071,.7071),
        vec2(-1,0),vec2(-.7071,-.7071),vec2(0,-1),vec2(.7071,-.7071));
    if (!inside)
    {
        for (int ring=0;ring<3;++ring)
        {
            float radius=ring==0 ? .008 : (ring==1 ? .034 : .076);
            for(int i=0;i<8;++i)
            {
                vec2 p=uv+directions[i]*aspect*radius;
                float tag=RefractionTag(p);
                if (!IsRefractive(tag)) continue;
                float d=VisibleDepth(p);
                if (d<z) { z=d; sourceTag=tag; }
            }
            if(z<1e7) break;
        }
        if (z>=1e7) return base;
    }
    bool feathered=sourceTag==FEATHERED_GLITCH_TAG;
    bool instanceGlitch=IsInstanceGlitch(sourceTag);
    bool glitch=feathered || sourceTag==GLITCH_TAG || instanceGlitch;
    float strength=instanceGlitch ? (INSTANCE_GLITCH_BASE-sourceTag)/255.0 : 1.0;
    // 明显靠前的遮挡物保持原色。贴近门板的压条与墙面按深度差渐变。
    float visibility=feathered ? 1.0-smoothstep(.105,.215,z-centerZ)
                               : (centerZ+.012<z ? 0.0 : 1.0);
    if (visibility<=0.0) return base;
    float reach=min(limit,.20*focal/max(z,0.05));
    if (reach*size.y<1.0) return base;

    // 以局部覆盖率和一阶矩估计边界法向。仅跨越外轮廓，衣缝和自遮挡不产生内描边。
    vec2 moment=vec2(0);
    float crossWeight=0.0;
    // Gather 采样覆盖 2×2 邻域。限制整个足迹，避免出画时采进对侧画面。
    vec2 margin=vec2(.51)/vec2(textureSize(normalInput,0));
    const vec2 rotations[5]=vec2[5](vec2(1,0),vec2(.95534,.29552),vec2(.82534,.56464),
                                  vec2(.62161,.78333),vec2(.36236,.93204));
    for(int ring=0;ring<5;++ring)
    {
        float r=(float(ring)+.5)*.2;
        float weight=1.0-r*r;
        for(int i=0;i<8;++i)
        {
            vec2 a=rotations[ring];
            vec2 dir=mat2(a.x,a.y,-a.y,a.x)*directions[i];
            vec2 p=uv+dir*aspect*(r*reach);
            vec4 tag=textureGather(normalInput,clamp(p,margin,1.0-margin),3);
            vec4 hits=vec4(equal(tag,vec4(FEATHERED_GLITCH_TAG)));
            if (instanceGlitch) hits=vec4(equal(tag,vec4(sourceTag)));
            else if (!feathered) hits+=vec4(equal(tag,vec4(REFRACTION_TAG)))+vec4(equal(tag,vec4(GLITCH_TAG)));
            float fraction=dot(hits,vec4(.25));
            float crossing=inside ? 1.0-fraction : fraction;
            if (crossing<=0.0) continue;
            // 门内也要计算被前景截住的边界，才能在截断前渐隐。
            if (!feathered)
            {
                float d=VisibleDepth(p);
                if (inside ? d<z-.018 : d>centerZ+.012) continue;
            }
            crossWeight+=crossing*weight;
            moment+=dir*(crossing*weight);
        }
    }
    // 整个可见表面都有连续的低频折射和色散。外部像素才需要命中邻域。
    if (!inside && crossWeight<.01) return base;
    vec2 n=moment/max(length(moment),1.2)*(inside ? 1.0 : -1.0);
    vec2 tangent=vec2(-n.y,n.x);
    float t=uPP.m_RefractionTime;
    // 取样相位与逐像素深度解耦，肢体交叠和衣服褶皱处也能连续流动。
    vec2 q=(uv-.5)/(aspect*.060);
    vec2 drift=FlowNoise(q*.49+vec2(.39,.55)*t);
    vec2 slow=FlowNoise(q*1.14+drift*.68+vec2(-.52,.91)*t);
    vec2 curl=FlowNoise(mat2(2.69,1.34,-1.34,2.69)*q+slow*.95+vec2(.87,1.43)*t);
    vec2 wisps=FlowNoise(q*vec2(9.2,6.8)+curl*1.09+vec2(-1.14,2.36)*t);
    vec2 flow=.54*slow+.32*curl+.14*wisps;
    float coverage=crossWeight/13.40;
    float width=clamp(1.09+slow.y*.48+curl.x*.38+wisps.y*.19,.49,1.64);
    // 内部共享同一片扰动场。外部同时衰减位移、光谱间距和混合权重。
    float envelope=inside ? 1.0 : smoothstep(.025,.56,coverage*width);
    float rim=smoothstep(.028,.99,coverage*width);
    float mask=inside ? 1.0 : smoothstep(.37,.96,coverage);
    float edge=0.0;
    if (feathered)
    {
        edge=FeatherDistance(uv,n*aspect*reach,inside,coverage);
        float ragged=edge+.165*slow.y+.084*curl.x+.044*wisps.y;
        // 条带在门板内先收束，色差和折射穿过几何交界后才散尽。
        envelope=smoothstep(-.82,.35,ragged)*smoothstep(-.86,-.50,edge)*visibility;
        mask=smoothstep(-.28,.58,ragged);
        rim=1.0-smoothstep(.0,.72,abs(ragged+.08));
        if (envelope<=0.0) return base;
    }
    vec2 warp=.134*drift+.098*slow+.033*curl;
    warp+=rim*(flow*.18+tangent*(.074*curl.y)+n*(.067*slow.x-.088));
    vec2 axis=vec2(.75,-.66)+flow*.53;
    float spread=.044+.016*slow.y+rim*(.072+.05*abs(curl.y));
    vec2 scale=aspect*reach*(feathered ? sqrt(envelope) : envelope);
    vec2 m=uv+warp*scale;
    vec2 s=axis*spread*scale;
    vec3 signal=vec3(1.0);
    if (glitch) signal=SignalGlitch(uv,t,mask,scale,m,s);
    // 门框与门扇存在几厘米落差。保持角色原来的严格深度检测。
    if (feathered) z-=.135;
    vec2 blur=(vec2(.024,.033)+flow*.034+(n*.088+tangent*.038)*rim)*scale;
    vec3 green=RefractedSample(m,z,base);
    vec3 red=RefractedSample(m+s,z,base);
    vec3 blue=RefractedSample(m-s,z,base);
    vec3 warm=RefractedSample(m+s*.64+blur,z,base);
    vec3 amber=RefractedSample(m+s*.78-blur*.73,z,base);
    vec3 cool=RefractedSample(m-s*.64-blur,z,base);
    vec3 azure=RefractedSample(m-s*.78+blur*.73,z,base);
    vec3 haze=(warm+cool+amber+azure)*.25;
    vec3 spectrum=vec3((warm.r+amber.r)*.5,haze.g,(cool.b+azure.b)*.5);
    vec3 dispersed=mix(vec3(red.r,green.g,blue.b),mix(spectrum,haze,.26),.56+.21*rim);
    float angle=clamp(dot(n,axis),-1.0,1.0);
    vec3 tint=angle>0.0 ? vec3(1.26,.93,.64) : vec3(.56,.84,1.39);
    dispersed*=mix(vec3(1.0),tint,rim*abs(angle));
    vec3 color=mix(base,dispersed*signal,envelope*.96);

    // 随覆盖率向外递减的相位让边缘颜色散开。三处采样均来自当前角色附近的实景。
    if (feathered ? edge<.26 : !inside)
    {
        float distanceOut=feathered ? max(-edge,0.0) : 1.0-sqrt(min(1.0,coverage));
        float phase=distanceOut*2.1-t*1.48;
        vec2 dissolve=FlowNoise(q*1.36+flow*.62+vec2(0,phase));
        float density=.53+.38*dissolve.x+.22*curl.y+.19*wisps.x;
        float fade=smoothstep(.035,.38,coverage*width)*(1.0-smoothstep(.54,1.08,coverage));
        if (feathered) fade=sqrt(envelope)*(1.0-smoothstep(-.14,.26,edge));
        float amount=fade*smoothstep(.04,.89,density);
        vec2 trail=uv+aspect*reach*(tangent*(.093*dissolve.y)-n*(.16+.76*distanceOut));
        vec2 feather=(n*.087+tangent*.11)*aspect*reach;
        vec3 fringe=(RefractedSample(trail,z,base)+RefractedSample(trail+feather,z,base)
                     +RefractedSample(trail-feather,z,base))*(1.0/3.0);
        fringe*=mix(vec3(1),tint,abs(angle));
        color=mix(color,fringe,amount*.47);
    }
    // 内部错位与轮廓外的消散一起淡出，原场景和物体透明度不变。
    return mix(base,color,strength);
}
#endif
