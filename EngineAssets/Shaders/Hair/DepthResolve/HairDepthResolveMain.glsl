#include "../HairVisibilityData.glsl"
#ifdef HAIR_PACKED_LIGHTING
#include "../HairPackedLighting.glsl"
layout(push_constant) uniform Constants { VansTransparencyResolveParamsGPU resolveRegion; };
#endif
layout(set=1, binding=10) uniform sampler2D opaqueDepth;
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
#ifdef HAIR_PACKED_LIGHTING
    uint scratch;
    if (HairPackedLightingReady(uvec2(pixel), resolveRegion, scratch))
    {
        gl_FragDepth = 0.0;
        return;
    }
#endif
    uint layer = hairLayerDepths[HairPixelBase(pixel, uint(textureSize(opaqueDepth, 0).x)) + HAIR_LAYER_COUNT - 1u];
    // Empty/partially occupied pixels retain opaque occlusion. Never modify main depth.
    float hairDepth = layer == 0xffffffffu ? 1.0 : uintBitsToFloat(layer);
    gl_FragDepth = min(hairDepth,texelFetch(opaqueDepth,pixel,0).r);
}
