#ifndef VANS_TRANSPARENCY_SURFACE_RESOLVE_GLSL
#define VANS_TRANSPARENCY_SURFACE_RESOLVE_GLSL
#include "TransparencyRetained.glsl"
#include "TransparencyResolveState.glsl"
#include "TransparencySuffix.glsl"
#include "TransparencyRainData.glsl"

// 原介质 owner 提供实际记录的相机前缀；局部着色不发起二次查询。
TransparencyTransport TransparencyQuerySurfacePrefix(vec2 uv, VansTransparencySurfaceRecordGPU surface,uint phase);
TransparencyTransport TransparencyEvaluateUnqueriedSurface(VansTransparencySurfaceRecordGPU surface,vec2 uv,TransparencyTransport prefix);
TransparencyTransport TransparencyEvaluateSurface(VansTransparencySurfaceRecordGPU surface,vec2 uv,uint phase,uint querySource,TransparencyTransport prefix,out bool nativeAlpha);
TransparencyTransport TransparencyRetainedCameraPrefix(VansTransparencySurfaceRecordGPU record,uint slot,vec2 uv,uint phase,out TransparencyTransport media,out TransparencyTransport rain)
{
    bool hair=(record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR;
    media=TransparencyIdentity();
    if(!hair || phase==VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX) media=TransparencyQuerySurfacePrefix(uv,record,phase);
    rain=rainTransport.header.enabled!=0u ? RainReadFilteredPrefix(slot) : TransparencyIdentity();
    return rainTransport.header.enabled!=0u ? TransparencyCompose(rain,media) : media;
}
TransparencyTransport TransparencyRetainedCameraSurface(VansTransparencySurfaceRecordGPU record,uint slot,vec2 uv,
    uint phase,TransparencyTransport surface,TransparencyTransport media,TransparencyTransport rain)
{
    if((record.kindAndFlags & VANS_TRANSPARENCY_FLAG_RADIANCE_QUERY)!=0u) return surface;
    bool hair=(record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR;
    if(!hair || phase==VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX)
        surface=TransparencySurfaceInCameraSpace(surface,media,record.kindAndFlags);
    if(rainTransport.header.enabled!=0u) surface=TransparencySurfaceInCameraSpace(surface,rain,0u);
    return surface;
}

bool TransparencyReadResidentSuffix(TransparencyRetainedRange range,uvec2 pixel,vec2 uv,uint layer,out vec3 localRadiance)
{
    localRadiance=vec3(0.0);
    uint count=range.frontCount+range.protectedCount;
    if(range.status!=TRANSPARENCY_RANGE_COMPLETE || layer>=count || transparencyFrame.peelCursorOffset!=0u) return false;
    vec3 background;
    if(!TransparencyReadResidentBackground(pixel,background)) return false;
    TransparencyTransport prefix=TransparencyIdentity();
    for(uint index=count;index>layer;--index)
    {
        uint sourceLayer=index-1u;
        VansTransparencySurfaceRecordGPU record=TransparencyReadRetainedSurface(range,sourceLayer);
        uint slot=TransparencyRetainedSlot(range,sourceLayer);
        TransparencyTransport media,rain;
        prefix=TransparencyRetainedCameraPrefix(record,slot,uv,VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX,media,rain);
        TransparencyTransport surface=TransparencyRetainedCameraSurface(record,slot,uv,VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX,
            TransparencyEvaluateUnqueriedSurface(record,uv,prefix),media,rain);
        background=TransparencyApply(surface,background);
    }
    if(any(lessThanEqual(prefix.transmittance,vec3(VANS_TRANSPARENCY_MIN_PREFIX_TRANSMITTANCE)))) return false;
    localRadiance=(background-prefix.radiance)/prefix.transmittance;
    return !any(isnan(localRadiance)) && !any(isinf(localRadiance));
}
vec4 TransparencyResolveSurfaceRange(TransparencyRetainedRange range,uvec2 pixel,vec2 uv,vec4 background,uint phase,uint querySource,
    inout TransparencyResolveState state)
{
    uint count=range.frontCount+range.protectedCount;
    vec4 resolved=background;
    for(uint index=0u;index<count;++index)
    {
        uint layer=transparencyFrame.peelCursorOffset!=0u ? index : count-1u-index;
        VansTransparencySurfaceRecordGPU record=TransparencyReadRetainedSurface(range,layer);
        bool hair=(record.kindAndFlags & VANS_TRANSPARENCY_KIND_MASK)==VANS_TRANSPARENCY_KIND_HAIR;
        TransparencyTransport prefix;
        bool nativeAlpha;
        uint slot=TransparencyRetainedSlot(range,layer);
        TransparencyTransport media,rain;
        prefix=TransparencyRetainedCameraPrefix(record,slot,uv,phase,media,rain);
        TransparencyTransport surface=TransparencyRetainedCameraSurface(record,slot,uv,phase,
            TransparencyEvaluateSurface(record,uv,phase,querySource,prefix,nativeAlpha),media,rain);
        if(!nativeAlpha) state.flags|=TRANSPARENCY_RESOLVE_GENERAL;
        state.transport=TransparencyCompose(surface,state.transport);
        float blendAlpha=hair ? 1.0-surface.transmittance.x : unpackHalf2x16(record.transmittanceBAndBlendAlpha).y;
        state.alphaRetention*=hair ? surface.transmittance.x : 1.0-blendAlpha;
        resolved=vec4(TransparencyApply(surface,resolved.rgb),blendAlpha+(1.0-blendAlpha)*resolved.a);
        state.flags|=TRANSPARENCY_RESOLVE_ACTIVE;
        TransparencyAccumulateTemporalSurface(state.temporal,record);
        if(phase==VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX)
            TransparencyInsertSuffix(pixel,uvec2(record.orderedDepth,record.stableToken),resolved.rgb,prefix);
    }
    return resolved;
}

vec4 TransparencyResolveSurfacePixel(uvec2 pixel,vec2 uv,vec4 background,out bool writeColor,uint phase,uint querySource,uint stateOffset)
{
    writeColor=false;
    TransparencyRetainedRange range=TransparencyGetRetainedRange(pixel);
    bool peeling=transparencyFrame.peelCursorOffset!=0u;
    if(!peeling && range.status!=TRANSPARENCY_RANGE_COMPLETE) return background;
    if(!peeling && phase==VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX && querySource==VANS_TRANSPARENCY_QUERY_RESIDENT_RECORDS)
    {
        TransparencyStoreResidentBackground(pixel,background.rgb);
        return background;
    }
    uint dense=TransparencyDensePixel(pixel,transparencyFrame);
    if(dense==VANS_TRANSPARENCY_EMPTY_KEY || range.status==TRANSPARENCY_RANGE_INVALID || range.status==TRANSPARENCY_RANGE_REPLAY) return background;
    stateOffset=TransparencyResolveStateOffset(transparencyFrame,stateOffset);
    uint pixels=transparencyFrame.frontKeyCapacity/VANS_TRANSPARENCY_FRONT_LAYER_COUNT;
    uint words=uint(transparencyMetadata.length());
    if(stateOffset==0u || pixels>words/VANS_TRANSPARENCY_RESOLVE_STATE_WORDS ||
        stateOffset>words-pixels*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS)
    {
        atomicOr(transparencyMetadata[transparencyFrame.metadataStatsOffset+VANS_TRANSPARENCY_STAT_CAPTURE_ERRORS],1u);
        return background;
    }
    uint base=stateOffset+dense*VANS_TRANSPARENCY_RESOLVE_STATE_WORDS;
    TransparencyResolveState state=peeling && transparencyFrame.peelIndex!=0u ?
        TransparencyLoadResolveState(base) : TransparencyIdentityResolveState();
    state.flags&=(TRANSPARENCY_RESOLVE_ACTIVE|TRANSPARENCY_RESOLVE_GENERAL);
    vec4 resolved=peeling && transparencyFrame.peelIndex!=0u ? TransparencyLoadResolvedColor(base) : background;
    if(range.status==TRANSPARENCY_RANGE_COMPLETE)
        resolved=TransparencyResolveSurfaceRange(range,pixel,uv,resolved,phase,querySource,state);
    bool complete=!peeling || transparencyFrame.peelIndex+1u==transparencyFrame.peelCount;
    if(complete && (state.flags&TRANSPARENCY_RESOLVE_ACTIVE)!=0u) state.flags|=TRANSPARENCY_RESOLVE_COMPLETE;
    TransparencyStoreResolveState(base,state,resolved);
    if(peeling)
    {
        uint cursorBase=transparencyFrame.peelCursorOffset+dense*VANS_TRANSPARENCY_PEEL_CURSOR_WORDS;
        uvec2 cursor=range.frontCount!=0u ? transparencyFrontKeys[range.frontStart+range.frontCount-1u] : uvec2(VANS_TRANSPARENCY_EMPTY_KEY);
        transparencyMetadata[cursorBase]=cursor.x;transparencyMetadata[cursorBase+1u]=cursor.y;
    }
    writeColor=complete && phase!=VANS_TRANSPARENCY_RESOLVE_BUILD_SUFFIX;
    return resolved;
}
#endif
