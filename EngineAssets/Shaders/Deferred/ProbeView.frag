#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#ifndef VANS_NO_SSGI
#define GI_RECEIVER_BINDING 34
#endif
#include "DeferredInputs.glsl"

layout(location = 0) in vec2 fragTexCoord;
void main()
{
    vec4 position = texture(gbufferInput2, fragTexCoord);
    vec4 material = texture(gbufferInput1, fragTexCoord);
    vec3 normal = DecalSafeNormal(texture(normalInput, fragTexCoord).xyz, vec3(0.0, 1.0, 0.0));
    vec4 surface = texture(gbufferInput0, fragTexCoord);
    ApplySurfaceDecals(fragTexCoord, DecodeDecalReceiverMaterialID(material.z),
        surface.rgb, normal, surface.w, material.y);
    vec3 geometry = ComputeDeferredGINormal(position.xyz, normal);
#ifndef VANS_NO_SSGI
    GI_SetReceiverVisibility(ivec2(gl_FragCoord.xy), position, geometry, round(material.z),
        max(length(dFdx(position.xyz)), length(dFdy(position.xyz))));
#endif
    vec3 color = GI_BlendRegionLighting(position.xyz, GIReceiverNormals(geometry, normal), 1.0);
    color *= max(deferredProbeDebug.y, 0.001);
    if (any(isnan(color)) || any(isinf(color))) color = vec3(1.0, 0.0, 1.0);
    outColor = vec4(max(color, vec3(0.0)), 1.0);
#ifndef VANS_NO_SSGI
    outDiffuseExitantRadiance = vec4(0.0);
#endif
}
