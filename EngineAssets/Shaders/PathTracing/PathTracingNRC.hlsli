#define ENABLE_NRC 1
#include "../../../External/NRC/Include/Nrc.hlsli"

[[vk::binding(45,0)]] RWStructuredBuffer<NrcPackedQueryPathInfo> queryPaths;
[[vk::binding(46,0)]] RWStructuredBuffer<NrcPackedTrainingPathInfo> trainingPaths;
[[vk::binding(47,0)]] RWStructuredBuffer<NrcPackedPathVertex> trainingVertices;
[[vk::binding(48,0)]] RWStructuredBuffer<NrcRadianceParams> queryParams;
[[vk::binding(49,0)]] RWStructuredBuffer<uint> queryCounters;
[[vk::binding(50,0)]] StructuredBuffer<float3> prediction;
[[vk::binding(51,0)]] ConstantBuffer<NrcConstants> neural;
[[vk::binding(52,0)]] RWStructuredBuffer<uint> lobeShare;

NrcContext PTNeuralContext(uint pixel, uint width)
{
    NrcBuffers b;
    b.queryPathInfo = queryPaths;
    b.trainingPathInfo = trainingPaths;
    b.trainingPathVertices = trainingVertices;
    b.queryRadianceParams = queryParams;
    b.countersData = queryCounters;
    NrcContext ctx = NrcCreateContext(neural,b,uint2(pixel%width,pixel/width));
    NrcSetSampleIndex(ctx,stepDI.ordinal);
    return ctx;
}

NrcProgressState PTNeuralHit(NrcContext ctx, inout NrcPathState state, PTHit hit, PTMaterial m,
    float3 view, uint bounce, bool special, inout float3 throughput, inout float3 sum)
{
    NrcSurfaceAttributes surface;
    surface.encodedPosition = NrcEncodePosition(hit.position,neural);
    surface.shadingNormal = hit.normal;
    surface.viewVector = view;
    surface.diffuseReflectance = m.baseColor * (1-m.metallic);
    surface.specularF0 = PTF0(m);
    surface.roughness = m.roughness;
    // Continue tracing non-PBR and singular interactions without learning or querying them.
    surface.isDeltaLobe = special || !m.roughness || abs(dot(view,hit.normal)) < 1e-5;
    return NrcUpdateOnHit(ctx,state,surface,hit.distance,bounce,throughput,sum);
}

void PTNeuralResolve(uint2 xy, uint pixel)
{
    float3 add = 0, diffuse = 0;
    for (uint i=0;i<frame.sampling.x;++i)
    {
        uint index = NrcCalculateQueryPathIndex(neural.frameDimensions,xy,i,neural.samplesPerPixel);
        NrcQueryPathInfo path = NrcUnpackQueryPathInfo(queryPaths[index]);
        if (path.queryBufferIndex == ~0u) continue;
        float3 value = path.prefixThroughput * max(0,NrcSanitizeNansInfs(NrcUnpackQueryRadiance(neural,prediction[path.queryBufferIndex])));
        add += value;
        if (di[0].forward.w>0)
            diffuse += value * (float3((lobeShare[index] >> uint3(0,10,20)) & 1023u)/1023.0);
    }
    float4 total = accumulation[pixel];
    total.rgb += add;
    accumulation[pixel] = total;
    if (di[0].forward.w<=0)
        radiance[xy] = float4(total.rgb/frame.sampling.x,1);
    else if (currentDI[pixel].surface.z)
    {
        float3 kd, ks;
        PTMaterialFactors(PTDIUnpack(currentDI[pixel],frame.camera.xyz),kd,ks);
        float4 d = inputDiffuse[xy], f = inputSpecular[xy];
        inputDiffuse[xy] = RELAX_FrontEnd_PackRadianceAndHitDist(d.rgb+diffuse/(frame.sampling.x*kd),d.w,true);
        inputSpecular[xy] = RELAX_FrontEnd_PackRadianceAndHitDist(f.rgb+max(add-diffuse,0)/(frame.sampling.x*ks),f.w,true);
    }
}
