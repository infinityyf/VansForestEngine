#ifndef VANS_TRANSPARENCY_RAIN_KERNEL_GLSL
#define VANS_TRANSPARENCY_RAIN_KERNEL_GLSL
#include "TransparencyRainData.glsl"
#define uDOF rainTransport
#include "../PostProcess/DepthOfField/DepthOfFieldKernel.glsl"
#undef uDOF
layout(set=1,binding=13) uniform sampler2D rainKernelPosition;
struct RainKernelSample { uint pixel; float weight; };
uint RainKernel(ivec2 pixel,out RainKernelSample samples[VANS_TRANSPARENCY_RAIN_KERNEL_SOURCES])
{
    ivec2 size=ivec2(rainTransport.header.width,rainTransport.header.height);
    vec2 uv=(vec2(pixel)+0.5)/vec2(size);
    samples[0]=RainKernelSample(uint(pixel.y)*uint(size.x)+uint(pixel.x),1.0);
    if (rainTransport.enableDOF==0 || rainTransport.maxCoC<=0.001) return 1u;
    float centerDepth=max(textureLod(rainKernelPosition,uv,0.0).w,0.0);
    if (centerDepth<=0.0001) return 1u;
    float coc=ComputeCoC(centerDepth);
    if (coc<=0.25) return 1u;
    vec2 positions[16]; float weights[16]; float weightSum=1.0;
    for (int i=0;i<16;++i)
    {
        positions[i]=uv+kSampleOffsets[i]*vec2(rainTransport.invRenderWidth,rainTransport.invRenderHeight)*coc;
        float depth=max(textureLod(rainKernelPosition,positions[i],0.0).w,0.0);
        weights[i]=0.0;
        if (depth<=0.0001) continue;
        weights[i]=clamp(max(ComputeCoC(depth),coc)/max(rainTransport.maxCoC,0.001),0.0,1.0);
        if (depth<centerDepth-max(centerDepth*0.01,0.05)) weights[i]*=0.35;
        weightSum+=weights[i];
    }
    samples[0].weight=1.0/max(weightSum,0.001);
    uint count=1u;
    float subTexelScale=exp2(float(min(rainTransport.header.subTexelPrecisionBits,16u)));
    for (int i=0;i<16;++i)
    {
        if (weights[i]==0.0) continue;
        vec2 source=positions[i]*vec2(size)-0.5;
        ivec2 origin=ivec2(floor(source));
        vec2 fraction=round(fract(source)*subTexelScale)/subTexelScale;
        for (int y=0;y<2;++y) for (int x=0;x<2;++x)
        {
            float weight=(x==0?1.0-fraction.x:fraction.x)*(y==0?1.0-fraction.y:fraction.y)*weights[i]/max(weightSum,0.001);
            if (weight==0.0) continue;
            ivec2 coordinate=((origin+ivec2(x,y))%size+size)%size;
            samples[count++]=RainKernelSample(uint(coordinate.y)*uint(size.x)+uint(coordinate.x),weight);
        }
    }
    return count;
}
#endif
