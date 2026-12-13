#ifndef VANS_RECT_SHADOW_PCSS_GLSL
#define VANS_RECT_SHADOW_PCSS_GLSL
#extension GL_EXT_nonuniform_qualifier : require
#include "PunctualShadowReceiver.glsl"
#include "PunctualShadowFace.glsl"
#include "PunctualShadowView.glsl"

// The owner supplies only the shared view records, not a lighting-system API.
PunctualShadowViewData GetRectShadowView(uint viewIndex);

#ifndef PUNCTUAL_SHADOW_CONSUMER_GI
float RectShadowCompareOutside(sampler2DShadow comparisonDepth[PUNCTUAL_SHADOW_ATLAS_COUNT],
    uint atlasIndex, vec2 sampleUV,
    float reference, vec2 depthParameters, uint firstView, uint sourceViewIndex)
{
    float sourceInverseDepth = reference * depthParameters.x + depthParameters.y;
    if (sourceInverseDepth <= 0.0) return 1.0;
    PunctualShadowViewData source = GetRectShadowView(sourceViewIndex);
    vec2 ndc = (sampleUV - source.atlasScaleBias.zw) / source.atlasScaleBias.xy * 2.0 - 1.0;
    vec3 rowX = vec3(source.worldToShadow[0][0], source.worldToShadow[1][0], source.worldToShadow[2][0]);
    vec3 rowY = vec3(source.worldToShadow[0][1], source.worldToShadow[1][1], source.worldToShadow[2][1]);
    vec3 forward = vec3(source.worldToShadow[0][3], source.worldToShadow[1][3], source.worldToShadow[2][3]);
    vec3 ray = forward + rowX * (ndc.x / dot(rowX, rowX)) + rowY * (ndc.y / dot(rowY, rowY));
    PunctualShadowViewData target = GetRectShadowView(firstView + uint(GetCubemapFaceIndex(ray)));
    vec4 projected = target.worldToShadow * vec4(ray, 0.0);
    float inverseDepth = sourceInverseDepth / projected.w;
    // Reproject before clamping: a point beyond this face's far plane can
    // still be occluded by depth already stored in the neighbouring face.
    float targetReference = clamp((inverseDepth - target.depthToInverseZ.y) / target.depthToInverseZ.x, 0.0, 1.0);
    vec2 targetUV = (projected.xy / projected.w * 0.5 + 0.5) * target.atlasScaleBias.xy + target.atlasScaleBias.zw;
    targetUV = clamp(targetUV, target.atlasClamp.xy, target.atlasClamp.zw);
    return textureLod(comparisonDepth[nonuniformEXT(atlasIndex)], vec3(targetUV, targetReference), 0.0);
}
#endif

// Cube PCSS estimates differ between projections. Only the overlap near a face
// boundary samples neighbours; continuous normalized weights also cover corners.
vec3 RectShadowFaceWeights(vec3 direction)
{
    vec3 magnitude = abs(direction);
    float largest = max(max(magnitude.x, magnitude.y), magnitude.z);
    if (largest < 1e-6) return vec3(0.0, 0.0, 1.0);
    vec3 weight = smoothstep(vec3(0.9), vec3(1.0), magnitude / largest);
    return weight / dot(weight, vec3(1.0));
}

// 矩形内的确定性低差异点；不旋转圆盘，也不引入逐帧噪声或历史资源。
vec2 RectShadowSample(int index, int count)
{
    int pair = index / 2;
    vec2 samplePoint = vec2((float(pair) + 0.5) / float(count),
        float(bitfieldReverse(uint(pair))) * 2.3283064365386963e-10 + 0.5 / float(count)) * 2.0 - 1.0;
    // Antipodal pairs keep the finite kernel centered on the emitter.
    return (index & 1) == 0 ? samplePoint : -samplePoint;
}

// CPU 已将两个源半轴投影到 Atlas UV；这里只按实际遮挡间距缩放。
float SampleRectShadowPCSS(PunctualShadowReceiver receiver, vec2 atlasUV,
    vec4 atlasClamp, vec4 sourceAxes, vec2 depthParameters,
    float inverseReceiverDepth, float inverseAtlasSize, float receiverTexelWorld,
    sampler2D rawDepth[PUNCTUAL_SHADOW_ATLAS_COUNT],
    sampler2DShadow comparisonDepth[PUNCTUAL_SHADOW_ATLAS_COUNT], uint atlasIndex, int quality,
    uint firstView, uint sourceViewIndex, vec2 sourceDepthAxes)
{
    mat2 axes = mat2(sourceAxes.xy, sourceAxes.zw);
    float determinant = sourceAxes.x * sourceAxes.w - sourceAxes.y * sourceAxes.z;
    if (abs(determinant) < 1e-14)
        return textureLod(comparisonDepth[nonuniformEXT(atlasIndex)], vec3(atlasUV, receiver.depth - receiver.depthBias), 0.0);

    // 搜索足迹先与本页求交；大灯近场不会反复读取 clamp 后的同一条边。
    float searchScale = max(depthParameters.y - inverseReceiverDepth, 0.0);
    vec2 searchExtent = (abs(sourceAxes.xy) + abs(sourceAxes.zw)) * searchScale;
    vec2 searchMinimum = max(atlasUV - searchExtent, atlasClamp.xy);
    vec2 searchMaximum = min(atlasUV + searchExtent, atlasClamp.zw);
    mat2 inverseAxes = mat2(sourceAxes.w, -sourceAxes.y,
        -sourceAxes.z, sourceAxes.x) / determinant;
    int blockerSamples = quality >= 3 ? 16 : (quality >= 2 ? 8 : 4);
    float blockerDepthSum = 0.0;
    float blockerCount = 0.0;
    float seedInverseDepth = 0.0;
    float atlasSize = 1.0 / inverseAtlasSize;
    float texelWorldPerDepth = receiverTexelWorld * inverseReceiverDepth;
    for (int i = 0; i < 16; ++i)
    {
        if (i >= blockerSamples) break;
        // 中心样本保留细遮挡；其余样本搜索实际二维发光足迹。
        vec2 sampleUV = i == 0 ? atlasUV : mix(searchMinimum, searchMaximum,
            RectShadowSample(i, blockerSamples) * 0.5 + 0.5);
        ivec2 texel = ivec2(floor(sampleUV * atlasSize));
        vec2 texelUV = (vec2(texel) + 0.5) * inverseAtlasSize;
        vec2 sourceOffset = inverseAxes * (texelUV - atlasUV);
        if (any(greaterThan(abs(sourceOffset), vec2(searchScale)))) continue;
        vec2 texelOffset = (texelUV - atlasUV) * atlasSize;
        float reference = receiver.depth + dot(receiver.depthGradient, texelOffset) - receiver.depthBias;
        if (reference <= 0.0 || reference >= 1.0) continue;
        float depth = texelFetch(rawDepth[nonuniformEXT(atlasIndex)], texel, 0).r;
        if (depth < reference)
        {
            // 线性距离只需一次仿射变换和倒数；避免极近的单个遮挡主导整片半影。
            float inverseBlockerAtTap = max(depth * depthParameters.x + depthParameters.y, 1e-6);
            float blockerDepth = 1.0 / inverseBlockerAtTap;
            float receiverDepthAtTap = 1.0 / max(reference * depthParameters.x + depthParameters.y, 1e-6);
            // 小于本采样位置约一个滤波 texel 的间距不可靠，保留中心 PCF 接触，
            // 不把墙面微起伏/深度离散误差放大成整片面积半影。
            if (receiverDepthAtTap - blockerDepth <= receiverDepthAtTap * texelWorldPerDepth * 1.5) continue;
            // A depth inside the broad search rectangle is not necessarily a
            // blocker for this emitter. Reproject its offset to emitter space
            // before allowing unrelated foreground geometry to shrink PCSS.
            float blockerScale = inverseBlockerAtTap - inverseReceiverDepth;
#ifndef PUNCTUAL_SHADOW_CONSUMER_GI
            float sourceDot = dot(sourceDepthAxes, sourceOffset);
            if (sourceDot >= 1.0) continue;
            blockerScale += inverseReceiverDepth * sourceDot;
#endif
            // A coarse sample just outside the emitter cone can still locate
            // its blocker plane. Keep the nearest such plane only as a seed
            // when no sample lands inside; never average unrelated depths in.
            seedInverseDepth = max(seedInverseDepth, inverseBlockerAtTap);
            if (any(greaterThan(abs(sourceOffset), vec2(blockerScale)))) continue;
            blockerDepthSum += blockerDepth;
            blockerCount += 1.0;
        }
    }
    if (blockerCount == 0.0 && seedInverseDepth == 0.0)
    {
        float reference = PunctualShadowComparisonDepth(receiver, vec2(0.0),
            fract(atlasUV * atlasSize - 0.5));
        return textureLod(comparisonDepth[nonuniformEXT(atlasIndex)], vec3(atlasUV, reference), 0.0);
    }

    float inverseBlockerDepth = blockerCount > 0.0 ? blockerCount / blockerDepthSum : seedInverseDepth;
    float filterScale = max(inverseBlockerDepth - inverseReceiverDepth, 0.0);
    // 一次确定接触处的抗锯齿核，不在 tap 循环中重复求长度。
    mat2 filterAxes = axes * filterScale;
    if (filterScale * max(length(sourceAxes.xy), length(sourceAxes.zw)) < inverseAtlasSize * 0.75)
        filterAxes = mat2(inverseAtlasSize * 0.75);
    int filterSamples = quality >= 3 ? 16 : 8;
    // Apply the same sub-texel receiver tolerance used by blocker rejection to
    // the broad filter. Otherwise nearby wall microgeometry is rejected during
    // search but becomes a false blocker again in comparison filtering.
    // d(depth)/dz converts this tolerance without a reciprocal in the tap loop.
    float filterDepthTolerance = texelWorldPerDepth * 1.5 / max(-depthParameters.x, 1e-6);
    float visibility = 0.0;
    float sampleCount = 0.0;
    for (int i = 0; i < 16; ++i)
    {
        if (i >= filterSamples) break;
        vec2 samplePoint = RectShadowSample(i, filterSamples);
        vec2 offset = filterAxes * samplePoint;
#ifndef PUNCTUAL_SHADOW_CONSUMER_GI
        if (firstView != 0xffffffffu)
        {
            // Side faces see an oblique emitter plane. The blocker plane must
            // lie between this emitter point and the receiver; otherwise this
            // source sample is unoccluded by that plane.
            float sourceDepth = dot(sourceDepthAxes, samplePoint);
            if (sourceDepth * inverseBlockerDepth >= 1.0)
            {
                visibility += 1.0;
                sampleCount += 1.0;
                continue;
            }
            offset /= max(1.0 - sourceDepth * inverseReceiverDepth, 1e-6);
        }
#endif
        vec2 sampleUV = atlasUV + offset;
        bool outside = any(lessThan(sampleUV, atlasClamp.xy)) || any(greaterThan(sampleUV, atlasClamp.zw));
#ifdef PUNCTUAL_SHADOW_CONSUMER_GI
        if (outside) continue;
#else
        if (outside && firstView == 0xffffffffu) continue;
#endif
        vec2 texelOffset = (sampleUV - atlasUV) * atlasSize;
#ifdef PUNCTUAL_SHADOW_CONSUMER_GI
        float reference = PunctualShadowComparisonDepth(receiver, texelOffset,
            fract(sampleUV * atlasSize - 0.5));
#else
        float reference = PunctualShadowComparisonDepthUnclamped(receiver, texelOffset,
            fract(sampleUV * atlasSize - 0.5));
        if (firstView == 0xffffffffu) reference = clamp(reference, 0.0, 1.0);
#endif
        reference -= max(reference * depthParameters.x + depthParameters.y, 0.0) * filterDepthTolerance;
        // Broad kernels may leave the face. Keep those samples by projecting
        // into the existing neighbour page instead of collapsing to hard PCF.
#ifdef PUNCTUAL_SHADOW_CONSUMER_GI
        visibility += textureLod(comparisonDepth[nonuniformEXT(atlasIndex)], vec3(sampleUV, reference), 0.0);
#else
        visibility += outside ? RectShadowCompareOutside(comparisonDepth, atlasIndex, sampleUV,
            reference, depthParameters, firstView, sourceViewIndex) :
            textureLod(comparisonDepth[nonuniformEXT(atlasIndex)], vec3(sampleUV, clamp(reference, 0.0, 1.0)), 0.0);
#endif
        sampleCount += 1.0;
    }
    return sampleCount > 0.0 ? visibility / sampleCount :
        textureLod(comparisonDepth[nonuniformEXT(atlasIndex)], vec3(atlasUV, receiver.depth - receiver.depthBias), 0.0);
}
#endif
