#define GI_WORLD_SET 4
#define GI_WORLD_ENABLED 1
#define PUNCTUAL_SHADOW_CONSUMER_GI 1
#include "../GIWorld/GIWorldQuery.glsl"
#include "../GIWorld/GIWorldScattering.glsl"
#include "../Lights/LightsData.glsl"
#include "../GIPointLight/GIDirectLighting.glsl"

#define GI_TRACE_MESH_SET 2
#define GI_INSTANCE_MATERIAL_SET 2
#include "../GI/GITraceGeometry.glsl"
#include "../GI/GIInstanceMaterial.glsl"

layout(set=2,binding=0) uniform accelerationStructureEXT ssgiScene;
layout(set=2,binding=10,std430) readonly buffer NearTraceEmission { vec4 emissionScale[]; } nearTraceEmission;
layout(set=2,binding=50) uniform sampler2D nearTraceTextures[];
layout(set=3,binding=8) uniform sampler2D nearTraceSunShadow;
layout(set=3,binding=9) uniform sampler2DShadow nearTracePunctualShadow[PUNCTUAL_SHADOW_ATLAS_COUNT];
layout(set=3,binding=16) uniform sampler2DArray nearTraceRectEmission;
layout(set=1,binding=8) uniform sampler2DArray nearTraceIrradiance[GI_MAX_REGION_COUNT];

bool SSGI_TraceNearSurface(vec3 origin, vec3 direction, float angularFootprint, out vec3 radiance)
{
    radiance=vec3(0);
    float minimum = min(0.002, 0.5 * nearTraceDistance);
    rayQueryEXT query;
    rayQueryInitializeEXT(query,ssgiScene,gl_RayFlagsNoneEXT,0xffu,origin,minimum,direction,nearTraceDistance);
    while(rayQueryProceedEXT(query))
    {
        if(rayQueryGetIntersectionTypeEXT(query,false)!=gl_RayQueryCandidateIntersectionTriangleEXT)continue;
        uint instance=rayQueryGetIntersectionInstanceIdEXT(query,false);
        GIInstanceMaterial material=instanceMaterialData.materials[instance];
        if(GIRejectMaterialFace(material,rayQueryGetIntersectionFrontFaceEXT(query,false)))continue;
        uint textureIndex=GICoverageTextureIndex(material);
        if(material.packedTextureIndex!=0xffffffffu && material.alphaCutoff>0.0 && textureIndex<2048u)
        {
            uint mesh=giTraceInstances.instances[instance];
            uvec3 triangle=GITraceTriangle(mesh,rayQueryGetIntersectionPrimitiveIndexEXT(query,false));
            vec2 uvWeights=rayQueryGetIntersectionBarycentricsEXT(query,false);
            vec3 bary=vec3(1.0-uvWeights.x-uvWeights.y,uvWeights);
            vec2 uv=GITraceInterpolatedAttribute(mesh,triangle,bary,1u).xy;
            if(GIRejectMaterialCoverage(material,textureLod(nearTraceTextures[nonuniformEXT(textureIndex)],uv,0.0)))continue;
        }
        rayQueryConfirmIntersectionEXT(query);
    }
    if(rayQueryGetIntersectionTypeEXT(query,true)!=gl_RayQueryCommittedIntersectionTriangleEXT)return false;

    float distance=rayQueryGetIntersectionTEXT(query,true);
    GIWorldHit worldHit=GIWorldTrace(origin,direction,minimum,distance,true);
    if(!worldHit.valid || worldHit.t<distance)return false;
    uint instance=rayQueryGetIntersectionInstanceIdEXT(query,true);
    GIInstanceMaterial material=instanceMaterialData.materials[instance];
    bool frontFace=rayQueryGetIntersectionFrontFaceEXT(query,true);
    if(GIProbeHitFacing(material,frontFace)<0.0)return true;

    uint mesh=giTraceInstances.instances[instance];
    uvec3 triangle=GITraceTriangle(mesh,rayQueryGetIntersectionPrimitiveIndexEXT(query,true));
    vec2 uvWeights=rayQueryGetIntersectionBarycentricsEXT(query,true);
    vec3 bary=vec3(1.0-uvWeights.x-uvWeights.y,uvWeights);
    mat3 normalTransform=transpose(mat3(rayQueryGetIntersectionWorldToObjectEXT(query,true)));
    vec3 a=GITraceAttribute(mesh,triangle.x,0u);
    vec3 b=GITraceAttribute(mesh,triangle.y,0u);
    vec3 c=GITraceAttribute(mesh,triangle.z,0u);
    vec3 geometry=normalize(normalTransform*cross(b-a,c-a))*(frontFace?1.0:-1.0);
    vec3 smoothNormal=normalTransform*GITraceInterpolatedAttribute(mesh,triangle,bary,2u);
    vec3 normal=dot(smoothNormal,smoothNormal)>1e-10?normalize(smoothNormal)*(frontFace?1.0:-1.0):geometry;
    if(!SSGI_IsFinite(vec4(geometry,1.0)) || !SSGI_IsFinite(vec4(normal,1.0)))return false;

    vec3 diffuse=vec3(0.5);
    vec3 emission=vec3(0);
    uint textureIndex=material.packedTextureIndex&GI_TEXTURE_INDEX_MASK;
    if(material.packedTextureIndex!=0xffffffffu && textureIndex+4u<2048u)
    {
        vec2 uv=GITraceInterpolatedAttribute(mesh,triangle,bary,1u).xy;
        diffuse=textureLod(nearTraceTextures[nonuniformEXT(textureIndex)],uv,0.0).rgb;
        if((material.packedTextureIndex&GI_CLOTH_FLAG)!=0u)
            diffuse*=material.clothDiffuseRoughness.rgb;
        else
            diffuse*=1.0-clamp(textureLod(nearTraceTextures[nonuniformEXT(textureIndex+2u)],uv,0.0).r,0.0,1.0);
        if((material.packedTextureIndex&GI_PURE_EMISSIVE_FLAG)!=0u)
        {
            emission=textureLod(nearTraceTextures[nonuniformEXT(textureIndex)],uv,0.0).rgb*nearTraceEmission.emissionScale[instance].rgb;
            diffuse=vec3(0);
        }
        else if((material.packedTextureIndex&GI_PBR_EMISSIVE_FLAG)!=0u)
            emission=textureLod(nearTraceTextures[nonuniformEXT(textureIndex+4u)],uv,0.0).rgb*nearTraceEmission.emissionScale[instance].rgb;
    }
    vec3 position=origin+direction*distance;
    vec3 direct=vec3(0);
    if(CalculateDirectDiffuse(position,normal,distance*angularFootprint,nearTraceRectEmission,nearTraceSunShadow,
        nearTracePunctualShadow,vec4(diffuse,1.0),direct)!=0u)return false;

    // The off-screen hit has no receiver visibility record from the GBuffer.
    receiverRecordValid=false;
    receiverRecordAlternate=false;
    receiverBiasLimits=vec4(0);
    GIProbeLighting bounced=GI_SampleProbeIrradianceAtlasVisible(0u,ivec3(GI_LayoutRegionWord(0u,2u).xyz),
        nearTraceIrradiance[0],giVisibilityAtlas[0],position,GIReceiverNormals(geometry,normal),
        GI_LayoutRegionMin(0u).xyz,GI_LayoutRegionSize(0u).xyz,min(GI_LayoutRegionSize(0u).w,0.05),0.0);
    vec3 indirect=min(bounced.irradiance*clamp(diffuse,0.0,1.0),vec3(nearIndirectLimit));
    radiance=GIWorldCompositeRadiance(emission+direct+indirect,worldHit.transmission,vec3(0),nearProbeLimit);
    return SSGI_IsFinite(vec4(radiance,1.0));
}
