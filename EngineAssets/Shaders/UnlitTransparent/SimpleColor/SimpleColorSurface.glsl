#ifndef VANS_SIMPLE_COLOR_SURFACE_GLSL
#define VANS_SIMPLE_COLOR_SURFACE_GLSL
layout(set=1, binding=0) uniform sampler2D baseColorTex;
layout(set=1, binding=1) uniform sampler2D normalMapTex;

vec4 EvaluateSimpleColorSurface(vec2 uv, vec3 normalWorld, vec3 positionWorld)
{
    vec4 texColor = texture(baseColorTex, uv);
    vec3 viewDir = normalize(cameraPosition.xyz - positionWorld);
    float NdotV = max(dot(normalize(normalWorld), viewDir), 0.0);
    float rim = 1.0 - NdotV;
    vec3 baseColor = texColor.rgb;
    float alpha = texColor.a * (0.4 + 0.4 * rim);
    return vec4(baseColor, alpha);
}
#endif
