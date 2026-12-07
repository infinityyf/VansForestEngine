struct SurfaceData
{
    vec3 displacement;
    vec3 dPdx;
    vec3 dPdz;
};

struct CascadeSample
{
    vec4 displacement;
    vec3 dPdx;
    vec3 dPdz;
};

layout(set=1,binding=1) uniform sampler2DArray displacementMap;
layout(set=1,binding=4) uniform sampler2DArray derivativeMap;
layout(set=1,binding=5) uniform sampler2D flowMap;

mat2 CascadeRotation(int c)
{
    // 仅波粒子旋转；FFT/Gerstner 的风向仍由原频谱生成器拥有。
    const float angles[4]=float[4](0.0,0.401425728,-0.296705973,0.645771823);
    float a=params.geometryParams.w==2 ? angles[c] : 0.0;
    return mat2(cos(a),sin(a),-sin(a),cos(a));
}
struct WaterFlowField {vec2 velocity;mat2 gradient;};
WaterFlowField SampleFlowField(vec2 p)
{
    WaterFlowField result;result.velocity=vec2(0);result.gradient=mat2(0);
    if(params.flowMapParams.x<=0 || params.flowMapParams.y<=0)return result;
    ivec2 size=textureSize(flowMap,0);
    vec2 uv=(p-params.flowMapWorld.xy)/params.flowMapWorld.zw*vec2(size)-.5;
    ivec2 i=ivec2(floor(uv));vec2 f=fract(uv);
    vec2 a=texelFetch(flowMap,(i%size+size)%size,0).xy;
    vec2 b=texelFetch(flowMap,((i+ivec2(1,0))%size+size)%size,0).xy;
    vec2 c=texelFetch(flowMap,((i+ivec2(0,1))%size+size)%size,0).xy;
    vec2 d=texelFetch(flowMap,((i+ivec2(1,1))%size+size)%size,0).xy;
    result.velocity=(mix(mix(a,b,f.x),mix(c,d,f.x),f.y)*2.0-1.0)*params.flowMapParams.y;
    vec2 scale=2.0*params.flowMapParams.y*vec2(size)/params.flowMapWorld.zw;
    result.gradient=mat2(mix(b-a,d-c,f.y)*scale.x,mix(c-a,d-b,f.x)*scale.y);
    return result;
}

// 一次采样路径同时提供位移及完整变形切线，VS/FS 共用旋转和相位约定。
CascadeSample SampleCascadePoint(vec2 p,float coverage,int cascade,WaterFlowField flowField)
{
    mat2 r=CascadeRotation(cascade),invR=transpose(r);
    vec2 q=r*p;
    vec2 uv0=q/coverage,uv1=uv0;
    float weight=1.0;
    if(params.flowMapParams.x>0.0 && params.flowMapParams.y>0.0)
    {
        vec2 flow=r*flowField.velocity;
        float cycle=params.flowMapParams.w;
        float phase=fract(params.spectrumScale.z*params.flowMapParams.z/cycle+float(cascade)*.173);
        weight=.5-.5*cos(6.28318530718*phase);
        uv0=(q-flow*(phase-.5)*cycle)/coverage;
        uv1=(q-flow*(fract(phase+.5)-.5)*cycle)/coverage;
    }
    CascadeSample result;
    vec4 d0=textureLod(displacementMap,vec3(uv0,cascade),0);
    result.displacement=weight==1.0 ? d0 : mix(textureLod(displacementMap,vec3(uv1,cascade),0),d0,weight);
    vec3 du0=textureLod(derivativeMap,vec3(uv0,cascade*2),0).xyz-vec3(1,0,0);
    vec3 dv0=textureLod(derivativeMap,vec3(uv0,cascade*2+1),0).xyz-vec3(0,0,1);
    vec3 du1=weight==1.0 ? du0 : textureLod(derivativeMap,vec3(uv1,cascade*2),0).xyz-vec3(1,0,0);
    vec3 dv1=weight==1.0 ? dv0 : textureLod(derivativeMap,vec3(uv1,cascade*2+1),0).xyz-vec3(0,0,1);
    mat2 j0=r,j1=r;
    if(params.flowMapParams.x>0 && params.flowMapParams.y>0)
    {
        float cycle=params.flowMapParams.w;
        float phase=fract(params.spectrumScale.z*params.flowMapParams.z/cycle+float(cascade)*.173);
        j0=r*(mat2(1)-flowField.gradient*(phase-.5)*cycle);
        j1=r*(mat2(1)-flowField.gradient*(fract(phase+.5)-.5)*cycle);
    }
    vec3 dx=mix(du1*j1[0].x+dv1*j1[0].y,du0*j0[0].x+dv0*j0[0].y,weight);
    vec3 dz=mix(du1*j1[1].x+dv1*j1[1].y,du0*j0[1].x+dv0*j0[1].y,weight);
    dx.xz=invR*dx.xz;dz.xz=invR*dz.xz;
    result.displacement.xz=invR*result.displacement.xz;
    result.dPdx=vec3(1,0,0)+dx;
    result.dPdz=vec3(0,0,1)+dz;
    return result;
}

// 河道复用首级脉冲波场，按局部流向变换；水深/岸距给出统一振幅上界。
SurfaceData SampleRiverSurface(vec2 p,vec2 velocity,vec4 properties)
{
    vec2 along=length(velocity)>.015 ? normalize(velocity) : vec2(1,0);
    mat2 basis=mat2(along,vec2(-along.y,along.x));
    float wavelength=params.riverRendering.w;
    float coverage=wavelength*256.0/24.0;
    float phase=fract(params.spectrumScale.z*.35);
    float weight=.5-.5*cos(6.28318530718*phase);
    vec2 local=transpose(basis)*p;
    vec2 travel=vec2(length(velocity)*properties.y/.35,0);
    vec2 uv0=(local-travel*(phase-.5))/coverage;
    vec2 uv1=(local-travel*(fract(phase+.5)-.5))/coverage;
    vec3 d=mix(textureLod(displacementMap,vec3(uv1,0),0).xyz,
        textureLod(displacementMap,vec3(uv0,0),0).xyz,weight);
    vec3 du=mix(textureLod(derivativeMap,vec3(uv1,0),0).xyz,
        textureLod(derivativeMap,vec3(uv0,0),0).xyz,weight)-vec3(1,0,0);
    vec3 dv=mix(textureLod(derivativeMap,vec3(uv1,1),0).xyz,
        textureLod(derivativeMap,vec3(uv0,1),0).xyz,weight)-vec3(0,0,1);
    float scale=params.spectrumScale.x/coverage;
    float bound=min(params.riverRendering.y,min(properties.w*.8,properties.z*.25))*properties.x;
    float invAmp=1.0/max(params.waveParticleParams0.x,.01);
    vec3 unit=tanh(d*invAmp);
    // 高度与水平位移共用限幅导数，避免浪峰的几何/法线脱离。
    vec3 gain=bound*vec3(.5,1,.5)*(1.0-unit*unit)*invAmp;
    d=bound*vec3(.5,1,.5)*unit;
    du*=gain*scale;dv*=gain*scale;
    du.xz=basis*du.xz;dv.xz=basis*dv.xz;d.xz=basis*d.xz;
    SurfaceData result;
    result.displacement=d;
    result.dPdx=vec3(1,0,0)+du*basis[0].x+dv*basis[1].x;
    result.dPdz=vec3(0,0,1)+du*basis[0].y+dv*basis[1].y;
    return result;
}
