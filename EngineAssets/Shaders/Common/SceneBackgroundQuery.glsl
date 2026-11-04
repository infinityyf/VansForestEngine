#ifndef VANS_SCENE_BACKGROUND_QUERY_GLSL
#define VANS_SCENE_BACKGROUND_QUERY_GLSL
// A screen background is camera-space radiance. An environment fallback is
// local radiance. Keep their conversion here, independent of material kind.
vec3 SceneBackgroundQueryRadiance(sampler2D background,vec2 uv,float lod,
    vec3 environment,vec3 prefixRadiance,vec3 prefixTransmittance,bool screenQuery)
{
    if(screenQuery && all(greaterThan(uv,vec2(0.001))) && all(lessThan(uv,vec2(0.999))))
        return textureLod(background,uv,lod).rgb;
    return prefixRadiance+prefixTransmittance*environment;
}
// Conjugate a local surface with its camera prefix without dividing by T.
// This also remains defined for an opaque media prefix and for HDR backgrounds.
vec3 SceneBackgroundQuerySurface(vec3 localSource,vec3 queryTransmission,float coverage,
    vec3 cameraBackground,vec3 prefixRadiance,vec3 prefixTransmittance)
{
    return prefixTransmittance*localSource+coverage*prefixRadiance+
        queryTransmission*(cameraBackground-prefixRadiance);
}
#endif
