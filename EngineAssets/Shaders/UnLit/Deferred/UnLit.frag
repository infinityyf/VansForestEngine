#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

layout(early_fragment_tests) in;
#include "../../Common/TangentNormal.glsl"
#include "../../Common/CameraData.glsl"
#include "../../Common/VansDrawSubmission.glsl"
#include "../../Common/MotionVector.glsl"
#include "../../Common/RefractionMask.glsl"
#include "../../BRDF/BRDFData.glsl"
#include "../../Weather/SurfaceWeather.glsl"

layout( location = 0 ) in vec2 frag_uv;
layout( location = 1 ) in vec3 normal_ws;
layout( location = 2 ) in vec3 tangent_ws;
layout( location = 3 ) in vec3 bitangent_ws;
layout( location = 4 ) in vec3 position_world;
layout( location = 5 ) in vec4 motion_current_clip;
layout( location = 6 ) in vec4 motion_previous_clip;
layout(location = 14) flat in float decalReceiverGroup;
// layout( set=2, binding=0 ) uniform sampler2D baseColor;
// layout( set=2, binding=1 ) uniform sampler2D normalMap;
// layout( set=2, binding=2 ) uniform sampler2D metalMap;
// layout( set=2, binding=3 ) uniform sampler2D roughnessMap;
// layout( set=2, binding=4 ) uniform sampler2D aoMap;
layout( set = 0, binding = 50 ) uniform sampler2D globalPBRTextures[];
//输出到MRT
layout (location = 0) out vec4 outNormal;
layout (location = 1) out vec4 outGBuffer0;
layout (location = 2) out vec4 outGBuffer1;
layout (location = 3) out vec4 outGBuffer2;
layout (location = 4) out vec2 outMotionVector;

layout(location=5) out float outTreeLocalVisibility;
void main() 
{
    outTreeLocalVisibility=1.0; 
    VansDrawData drawData = VansGetDrawData();
    int materialIndex = drawData.materialIndex;
    //从globalbuffer里获取pbr参数
    MaterialPayload materialData = materialDataBuffer.materials[materialIndex];
    vec3 albedoParam = materialData.albedo.rgb;
    float roughnessParam = materialData.roughness;
    float metallicParam = materialData.metallic;
    float aoParam = materialData.ao;

    //采样其他 PBR 纹理 (通过 Bindless 索引)
    vec3 albedo = albedoParam * texture(globalPBRTextures[nonuniformEXT(materialIndex * 5 + 0)], frag_uv, MaterialMipBias).rgb;
    vec3 normal_sample = texture(globalPBRTextures[nonuniformEXT(materialIndex * 5 + 1)], frag_uv, MaterialMipBias).rgb;
    vec4 metallicTexel = texture(globalPBRTextures[nonuniformEXT(materialIndex * 5 + 2)], frag_uv, MaterialMipBias);
    float metallic = metallicParam * metallicTexel.r;
    float specular = VansResolvePbrSpecular(materialData.albedo.w, metallicTexel.g);
    float roughness = roughnessParam * texture(globalPBRTextures[nonuniformEXT(materialIndex * 5 + 3)], frag_uv, MaterialMipBias).r;
    float ao = aoParam * texture(globalPBRTextures[nonuniformEXT(materialIndex * 5 + 4)], frag_uv, MaterialMipBias).r;

    normal_sample = VansDecodeTangentNormal(normal_sample);
    mat3 TBN = mat3(normalize(tangent_ws), normalize(bitangent_ws), normalize(normal_ws));
    vec3 normal = normalize(TBN * normal_sample);
    // Material-owned two-sided passes must shade the visible side of thin surfaces.
    if (!gl_FrontFacing) normal = -normal;
    float puddleAmount = -1.0;
    uint groundWeatherEffects = uint(max(drawData.passUser0, 0));
    if (groundWeatherEffects != 0u)
    {
        puddleAmount = 0.0;
        SurfaceWeatherApplyGround(albedo, roughness, normal,
            normalize(normal_ws), TBN, position_world.xz,
            groundWeatherEffects, puddleAmount);
    }

    

    vec3 fresnel0 = vec3(0.04);
    
    // -8 是非积水 PBR 的局部折射标记；贴花接收组与材质索引保持原值。
    outNormal = vec4(normal, EncodeRefractionMask(drawData.passUser0, puddleAmount));
    outGBuffer0 = vec4(albedo, roughness);
    // PBR 的 w 未参与材质计算；负整数携带弹坑接收组，0 表示未绑定。
    outGBuffer1 = vec4(metallic, ao, VansEncodePbrSpecularId(specular),
        -decalReceiverGroup);

    float linearDepth = (ViewMatrix * vec4(position_world, 1.0)).z;
    outGBuffer2 = vec4(position_world, -linearDepth);
    outMotionVector = VansMotionVectorFromClip(motion_current_clip, motion_previous_clip);
}
