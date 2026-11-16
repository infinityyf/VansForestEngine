#ifndef VANS_CLOUD_VIEW_PREFIX_QUERY_GLSL
#define VANS_CLOUD_VIEW_PREFIX_QUERY_GLSL
uint cutCursor,cutEnd;
vec2 reconstructedDistances,sourceDistances;
float CutFraction(uint index)
{
    return clamp((QueryCutDistance(index)-reconstructedDistances.x)/(reconstructedDistances.y-reconstructedDistances.x),0.0,1.0);
}
void ObserveCloudViewStep(float start,float end,ParticipatingMediaSample medium,vec3 scattering,vec3 tau)
{
    while (cutCursor < cutEnd)
    {
        if (!QueryCutRequired(cutCursor)) { ++cutCursor; continue; }
        float distance = mix(sourceDistances.x,sourceDistances.y,CutFraction(cutCursor));
        if (distance > end) break;
        vec3 partialS = scattering,partialTau = tau;
        IntegrateParticipatingMediaStep(medium,clamp(distance-start,0.0,end-start),partialS,partialTau);
        // scratch 后三分量暂存 tau；只由本 invocation 写入和消费。
        TransparencyWriteMediaPrefix(CutPrefixOffset(cutCursor)+VANS_TRANSPARENCY_MEDIA_PREFIX_WORDS,
            TransparencyTransport(partialS,partialTau));
        ++cutCursor;
    }
}
#define VANS_CLOUD_VIEW_OBSERVE_STEP
#include "CloudViewIntegration.glsl"

void main()
{
    if (gl_GlobalInvocationID.x >= resolveRegion.width || gl_GlobalInvocationID.y >= resolveRegion.height) return;
    uvec2 pixel = gl_GlobalInvocationID.xy+uvec2(resolveRegion.x,resolveRegion.y);
    if (pixel.x >= transparencyFrame.width || pixel.y >= transparencyFrame.height || transparencyFrame.mediaPrefixOffsetWords == 0u) return;
    uint count;
    if (TransparencyMediaQueryStatus()!=0u || !PrepareQueryCuts(pixel,count)) return;
    vec2 uv = (vec2(pixel)+0.5)/vec2(transparencyFrame.width,transparencyFrame.height);
    vec3 ray = AtmosphereWorldDirectionFromUv(uv);
    float terminal = CloudSurfaceTerminalDistance(uv);
    vec3 cloudS,cloudTau;
    float cloudOnlyTau,coverage;
    ReconstructCloudInterval(uv,terminal,cloudS,cloudTau,cloudOnlyTau,reconstructedDistances,coverage);
    reconstructedDistances=clamp(reconstructedDistances,vec2(0.0),vec2(terminal));
    bool hasCloud = coverage > 1.0e-6 && reconstructedDistances.y > reconstructedDistances.x && cloudOnlyTau > 1.0e-6;
    uint firstInside = count;
    cutEnd = 0u;
    for (uint i=0u;i<count;++i)
    {
        if (!QueryCutRequired(i)) continue;
        PrepareQueryCut(i);
        TransparencyWriteMediaPrefix(CutPrefixOffset(i),TransparencyTransport(vec3(0.0),vec3(0.0)));
        float distance = QueryCutDistance(i);
        if (hasCloud && distance > reconstructedDistances.x && distance < reconstructedDistances.y)
        { firstInside = min(firstInside,i); cutEnd = i+1u; }
    }
    if (firstInside < cutEnd)
    for (int y=0;y<2;++y) for (int x=0;x<2;++x)
    {
        AtmosphereCloudFootprintSample sampleValue = GetAtmosphereCloudFootprintSample(uv,terminal,x,y);
        if (sampleValue.weight <= 0.0) continue;
        sourceDistances = sampleValue.distances;
        cutCursor = firstInside;
        vec2 sourceUv = (vec2(sampleValue.texel)+0.5)/vec2(textureSize(atmosphereCloudResult,0));
        // 使用原云积分发布的同帧射线终点；查询不能另行重建并引入区间漂移。
        vec4 sourceDepth=texelFetch(atmosphereCloudDepth,sampleValue.texel,0);
        float sourceTerminal=sourceDepth.b;
        if (isnan(sourceTerminal) || isinf(sourceTerminal) || sourceTerminal <= 0.0)
        {
            TransparencyReportMediaQueryError(VANS_TRANSPARENCY_MEDIA_QUERY_INVALID_INPUT);
            return;
        }
        CloudViewInterval integrated = IntegrateCloudViewRay(sourceUv,sourceTerminal,sourceDistances,sourceDepth.a);
        uint queryErrors = cutCursor != cutEnd ? VANS_TRANSPARENCY_MEDIA_QUERY_INCOMPLETE_CUTS : 0u;
        if (any(notEqual(integrated.distances,sourceDistances))) queryErrors |= VANS_TRANSPARENCY_MEDIA_QUERY_SOURCE_INTERVAL_MISMATCH;
        if (queryErrors != 0u)
        {
            // 保留原拒绝条件，区分未完成 cut 与同帧源区间不一致。
            TransparencyReportMediaQueryError(queryErrors);
            return;
        }
        vec3 storedS = texelFetch(atmosphereCloudResult,sampleValue.texel,0).rgb;
        float weight = sampleValue.weight/coverage;
        for (uint i=firstInside;i<cutEnd;++i)
        {
            if (!QueryCutRequired(i)) continue;
            uint offset = CutPrefixOffset(i);
            TransparencyTransport partial = TransparencyReadMediaPrefix(offset+VANS_TRANSPARENCY_MEDIA_PREFIX_WORDS);
            vec3 s,t;
            ReconstructCloudViewPrefix(partial.radiance,partial.transmittance,
                integrated.scattering,integrated.opticalDepth,storedS,sampleValue.opticalDepth.rgb,false,s,t);
            TransparencyTransport sum = TransparencyReadMediaPrefix(offset);
            TransparencyWriteMediaPrefix(offset,TransparencyTransport(sum.radiance+weight*s,sum.transmittance+weight*t));
        }
    }
    for (uint i=0u;i<count;++i)
    {
        if (!QueryCutRequired(i)) continue;
        uint offset = CutPrefixOffset(i);
        float distance = QueryCutDistance(i);
        vec3 clearS,clearTau;
        ExtractBaseMediaInterval(uv,ray,0.0,distance,clearS,clearTau);
        TransparencyTransport value = TransparencyTransport(clearS,exp(-min(clearTau,vec3(80.0))));
        if (hasCloud && distance > reconstructedDistances.x)
        {
            TransparencyTransport joint = distance >= reconstructedDistances.y
                ? TransparencyTransport(cloudS,exp(-min(cloudTau,vec3(80.0))))
                : TransparencyReadMediaPrefix(offset);
            // 重建仍在线性 T 域；与背景相同的数值下限仅在重建完成后应用。
            joint.transmittance = max(joint.transmittance,vec3(1.0e-6));
            vec3 beforeS,beforeTau;
            ExtractBaseMediaInterval(uv,ray,0.0,reconstructedDistances.x,beforeS,beforeTau);
            TransparencyTransport cloudy = TransparencyCompose(TransparencyTransport(beforeS,exp(-min(beforeTau,vec3(80.0)))),joint);
            if (distance > reconstructedDistances.y)
            {
                vec3 afterS,afterTau;
                ExtractBaseMediaInterval(uv,ray,reconstructedDistances.y,distance,afterS,afterTau);
                cloudy = TransparencyCompose(cloudy,TransparencyTransport(afterS,exp(-min(afterTau,vec3(80.0)))));
            }
            value = TransparencyTransport(mix(value.radiance,cloudy.radiance,coverage),
                max(mix(value.transmittance,cloudy.transmittance,coverage),vec3(1.0e-6)));
        }
        TransparencyWriteMediaPrefix(offset,value);
    }
#ifdef VANS_CLOUD_VIEW_QUERY_FINALIZE
    PublishHairPackedLighting(pixel, count);
#endif
}

#endif
