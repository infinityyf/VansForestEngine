#ifndef SSGI_IRRADIANCE_FALLBACK_GLSL
#define SSGI_IRRADIANCE_FALLBACK_GLSL
layout(set=1,binding=20) uniform sampler2DArray giIrradianceAtlas[GI_MAX_REGION_COUNT];

// 仅用于没有合格屏幕锚点的像素。这里返回真实 E/π，不把它写成逐方向 L。
vec4 SSGI_UnsupportedIrradiance(ivec2 pixel,vec4 position,vec3 geometry,vec3 normal,
    float material,float footprint,float translucency,out float response)
{
    vec3 minimum=GI_LayoutRegionMin(0u).xyz;
    vec4 size=GI_LayoutRegionSize(0u);
    ivec3 counts=ivec3(GI_LayoutRegionWord(0u,2u).xyz);
    GI_SetReceiverVisibility(pixel,position,geometry,material,footprint);
    GIProbeLighting front=GI_SampleProbeIrradianceAtlasVisible(0u,counts,giIrradianceAtlas[0],giVisibilityAtlas[0],
        position.xyz,GIReceiverNormals(geometry,normal),minimum,size.xyz,size.w,0.0);
    vec3 color=front.irradiance;
    response=SSGI_ContributionResponse(color,front.visibilityCorrection);
    float known=front.published;
    if(translucency>0.0)
    {
        GI_SetReceiverVisibility(pixel,position,-geometry,material,footprint);
        GIProbeLighting back=GI_SampleProbeIrradianceAtlasVisible(0u,counts,giIrradianceAtlas[0],giVisibilityAtlas[0],
            position.xyz,GIReceiverNormals(-geometry,-normal),minimum,size.xyz,size.w,0.0);
        color=mix(front.irradiance,max(front.irradiance,back.irradiance),translucency);
        vec3 previous=mix(front.irradiance-front.visibilityCorrection,
            max(front.irradiance-front.visibilityCorrection,back.irradiance-back.visibilityCorrection),translucency);
        response=SSGI_ContributionResponse(color,color-previous);
        known=min(known,mix(1.0,back.published,translucency));
    }
    return vec4(max(color,vec3(0)),known);
}
#endif
