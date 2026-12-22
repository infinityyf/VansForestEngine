#version 450
#extension GL_GOOGLE_include_directive : require

// Final composite order:
// Bloom -> Exposure -> White Balance -> Tone Mapping -> Color Grading.

layout(set = 1, binding = 0) uniform sampler2D colorInput;
layout(set = 1, binding = 1) uniform sampler2D bloomResult;
layout(set = 1, binding = 2) uniform sampler2D exposureEV;
layout(set = 1, binding = 3) uniform PostProcessParams
{
    // Exposure
    float  m_ExposureCompensation;
    int    m_EnablePostProcess;
    float  m_RefractionTime;
    float  m_RefractionFocalScale;

    // Bloom
    float  m_BloomIntensity;
    float  m_BloomScatter;
    float  m_RefractionLeft;
    float  m_RefractionTop;

    // Tone Mapping
    int    m_ToneMapperType;
    float  m_WhitePoint;
    float  m_RefractionRight;
    float  m_RefractionBottom;

    // Color Grading
    int    m_EnableColorGrading;
    float  m_Contrast;
    float  m_Saturation;
    float  m_HueShift;

    float  _padTemperature;
    float  _padTint;
    float  _pad7;
    float  m_DebugPassthrough;

	float  m_TimelineFadeColorR;
	float  m_TimelineFadeColorG;
	float  m_TimelineFadeColorB;
	float  m_TimelineFadeOpacity;

    int    m_EnableDOF;
    int    m_EnableAutoExposure;
    float  _pad9;
    float  _pad10;
    vec4 m_WhiteBalanceR;
    vec4 m_WhiteBalanceG;
    vec4 m_WhiteBalanceB;
    float m_ColorGainR,m_ColorGainG,m_ColorGainB,_padGain;
    int m_EnableMotionBlur;
    float m_ShutterFraction;
    int m_MotionBlurSamples;
    float m_MotionBlurMaxRadius;
    int m_EnableChromaticAberration;
    float m_ChromaticAberrationPixels;
    int m_EnableVignette;
    float m_VignetteIntensity;
    float m_VignetteSmoothness;
    int m_EnableFilmGrain;
    float m_FilmGrainIntensity,m_FilmGrainSeed;
    vec4 m_DepthUnproject;
    vec4 m_GradingSettings;
    vec4 m_GlobalGamma;
    vec4 m_GlobalOffset;
    vec4 m_TonalGrading[15];
    vec4 m_FilmCurve[2];
    vec4 m_LocalExposure[2];
    vec4 m_LensFlare[2];
} uPP;
layout(set=1,binding=4) uniform sampler2D motionInput;
layout(set=1,binding=5) uniform sampler2D depthInput;
layout(set=1,binding=6) uniform sampler2D luminanceInput;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outColor;

float Luminance(vec3 rgb)
{
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

vec3 ACESFilm(vec3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 ReinhardExtended(vec3 x, float whitePoint)
{
    float wp2 = whitePoint * whitePoint;
    return x * (1.0 + x / wp2) / (1.0 + x);
}

#include "PostProcessColor.glsl"

vec3 RGBtoHSV(vec3 c)
{
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 HSVtoRGB(vec3 c)
{
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

vec2 ColorUV(vec2 uv)
{
    vec2 texel=1.0/vec2(textureSize(colorInput,0));
    return clamp(uv,texel*0.5,vec2(1.0)-texel*0.5);
}
vec3 LensSample(vec2 uv)
{
    if(uPP.m_EnableChromaticAberration==0)return texture(colorInput,ColorUV(uv)).rgb;
    vec2 radial=uv-0.5;
    float radius=length(radial)*2.0;
    vec2 offset=radial*radius*uPP.m_ChromaticAberrationPixels/vec2(textureSize(colorInput,0));
    return vec3(texture(colorInput,ColorUV(uv+offset)).r,
        texture(colorInput,ColorUV(uv)).g,texture(colorInput,ColorUV(uv-offset)).b);
}
float LinearDepth(float z)
{
    float denominator=z*uPP.m_DepthUnproject.z-uPP.m_DepthUnproject.w;
    return abs(denominator)>1e-8 ? abs((uPP.m_DepthUnproject.x-z*uPP.m_DepthUnproject.y)/denominator) : 1e8;
}
#include "EdgeRefraction.glsl"

void MotionSurface(vec2 uv,out float depth,out vec2 velocity)
{
    ivec2 size=textureSize(depthInput,0);
    ivec2 origin=ivec2(floor(uv*vec2(size)-0.5));
    depth=1e30;velocity=vec2(0.0);
    for(int y=0;y<2;++y)for(int x=0;x<2;++x)
    {
        ivec2 coord=clamp(origin+ivec2(x,y),ivec2(0),size-1);
        float candidate=LinearDepth(texelFetch(depthInput,coord,0).r);
        if(candidate<depth)
        {depth=candidate;velocity=texelFetch(motionInput,coord,0).rg;}
    }
}
vec3 SceneLensColor(vec2 uv)
{
    vec3 center=LensSample(uv);
    if(uPP.m_EnableMotionBlur==0 || uPP.m_ShutterFraction<=0.0 || uPP.m_MotionBlurMaxRadius<=0.0)return center;
    float centerDepth;vec2 velocity;
    MotionSurface(uv,centerDepth,velocity);
    if(any(isnan(velocity))||any(isinf(velocity)))return center;
    vec2 outputSize=vec2(textureSize(colorInput,0));
    vec2 radius=velocity*(0.5*uPP.m_ShutterFraction);
    float pixels=length(radius*outputSize);
    if(pixels<0.25)return center;
    radius*=min(1.0,uPP.m_MotionBlurMaxRadius/max(pixels,0.001));
    int samples=min(uPP.m_MotionBlurSamples,max(4,int(ceil(min(pixels,uPP.m_MotionBlurMaxRadius)*2.0))));
    vec3 sum=center;float weights=1.0;
    for(int i=0;i<24;++i)
    {
        if(i>=samples)break;
        float t=((float(i)+0.5)/float(samples))*2.0-1.0;
        vec2 sampleUV=ColorUV(uv+radius*t);
        float sampleDepth;vec2 sampleVelocity;
        MotionSurface(sampleUV,sampleDepth,sampleVelocity);
        // 深度分层抑制前后景互相拖色；单层速度不伪装成透明多层重建。
        float difference=abs(sampleDepth-centerDepth)/max(centerDepth,0.01);
        float weight=(1.0-abs(t)*0.5)*exp2(-difference*64.0);
        sum+=LensSample(sampleUV)*weight;weights+=weight;
    }
    return sum/weights;
}
float Grain(vec2 pixel)
{
    vec3 seed=fract(vec3(pixel.xyx)*0.1031+uPP.m_FilmGrainSeed*vec3(0.013,0.017,0.019));
    seed+=dot(seed,seed.yzx+33.33);
    float a=fract((seed.x+seed.y)*seed.z);
    seed=fract(seed*vec3(13.37,19.19,23.23)+0.37);
    return (a+fract((seed.x+seed.y)*seed.z)-1.0)*2.449489743;
}

void main()
{
    vec2 uv;
    uv.x = fragTexCoord.x * 0.5 + 0.5;
    uv.y = -fragTexCoord.y * 0.5 + 0.5;

    vec2 colorTexel = 1.0 / vec2(textureSize(colorInput, 0));
    vec2 colorUV = clamp(uv, colorTexel * 0.5, vec2(1.0) - colorTexel * 0.5);
    vec3 hdr = texture(colorInput, colorUV).rgb;
    if (uPP.m_DebugPassthrough > 0.5)
    {
        vec3 debugColor = hdr;
        if (any(isnan(debugColor)) || any(isinf(debugColor)))
            debugColor = vec3(1.0, 0.0, 1.0);
        else if (uPP.m_DebugPassthrough < 1.5)
            debugColor = debugColor / (vec3(1.0) + max(debugColor, vec3(0.0)));
        outColor = vec4(clamp(debugColor, 0.0, 1.0), 1.0);
        return;
    }
    hdr = EdgeRefraction(colorUV, SceneLensColor(colorUV));
    vec2 bloomTexel = 1.0 / vec2(textureSize(bloomResult, 0));
    vec2 bloomUV = clamp(uv, bloomTexel * 0.5, vec2(1.0) - bloomTexel * 0.5);
    vec3 bloom = uPP.m_BloomIntensity>0.0 ? texture(bloomResult, bloomUV).rgb : vec3(0.0);

	float currentEV = uPP.m_EnableAutoExposure != 0
        ? texelFetch(exposureEV, ivec2(0, 0), 0).r
        : 0.0;
	if (isnan(currentEV) || isinf(currentEV))
		currentEV = 0.0;
    float exposure = uPP.m_EnablePostProcess!=0 ? currentEV + uPP.m_ExposureCompensation : 0.0;
    hdr *= exp2(exposure + LocalExposureCorrection(colorUV,hdr,exposure));
    hdr += (bloom * uPP.m_BloomIntensity + LensFlare(uv)) * exp2(exposure);

    if (uPP.m_EnableColorGrading != 0)
        hdr = max(vec3(dot(uPP.m_WhiteBalanceR.xyz,hdr),dot(uPP.m_WhiteBalanceG.xyz,hdr),
            dot(uPP.m_WhiteBalanceB.xyz,hdr)),vec3(0.0))*vec3(uPP.m_ColorGainR,uPP.m_ColorGainG,uPP.m_ColorGainB);
    if(uPP.m_EnableColorGrading!=0 && uPP.m_GradingSettings.x>0.5)
        hdr=GradeColor(hdr,false);

    vec3 ldr;
    if (uPP.m_EnablePostProcess==0 || uPP.m_ToneMapperType == 0)
        ldr = clamp(hdr, 0.0, 1.0);
    else if (uPP.m_ToneMapperType == 1)
        ldr = FilmicToneMap(hdr);
    else
        ldr = ReinhardExtended(hdr, uPP.m_WhitePoint);

    if (uPP.m_EnableColorGrading != 0 && uPP.m_GradingSettings.x<0.5)
    {
        ldr = GradeColor(ldr,true);
    }
    if(uPP.m_EnableColorGrading!=0 && abs(uPP.m_HueShift)>0.001)
    { vec3 hsv=RGBtoHSV(ldr); hsv.x=fract(hsv.x+uPP.m_HueShift); ldr=HSVtoRGB(hsv); }

    if(uPP.m_EnableVignette!=0)
    {
        vec2 edge=(uv-0.5)*2.0;
        float attenuation=smoothstep(1.0-uPP.m_VignetteSmoothness,1.41421356,length(edge));
        ldr*=1.0-attenuation*uPP.m_VignetteIntensity;
    }
    if(uPP.m_EnableFilmGrain!=0)
    {
        float lum=clamp(Luminance(ldr),0.0,1.0);
        float response=smoothstep(0.0,0.1,lum)*(1.0-smoothstep(0.8,1.0,lum));
        ldr+=Grain(gl_FragCoord.xy)*uPP.m_FilmGrainIntensity*response;
    }
	vec3 fadeColor = vec3(
		uPP.m_TimelineFadeColorR,
		uPP.m_TimelineFadeColorG,
		uPP.m_TimelineFadeColorB);
	ldr = mix(ldr, fadeColor, clamp(uPP.m_TimelineFadeOpacity, 0.0, 1.0));

	outColor = vec4(clamp(ldr, 0.0, 1.0), 1.0);
}
