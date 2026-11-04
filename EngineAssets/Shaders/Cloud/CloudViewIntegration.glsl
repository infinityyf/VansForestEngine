#ifndef VANS_CLOUD_VIEW_INTEGRATION_GLSL
#define VANS_CLOUD_VIEW_INTEGRATION_GLSL
// Cloud 域唯一的视图积分器。背景和表面 cuts 共用原噪声、光照、步进及不透明闭合。
#include "../Common/CloudCommon.glsl"
#include "../Common/CloudLightingHP.glsl"
#include "CloudViewPrefix.glsl"
const float MARCH_MAX_STEP_M = 80.0;   // 单步最大路径长度（米），控制采样分辨率
const int   MARCH_STEPS_MIN  = 32;     // 最少步数（防止极薄云欠采样）
const int   MARCH_STEPS_MAX  = 128;    // 最多步数（性能上限，对应 128 × 80m = 10240m）
const float TRANSMIT_CUTOFF  = 0.01;   // 透射率低于此值时提前终止
const float OPAQUE_OPTICAL_DEPTH = 13.815510558;


struct CloudViewInterval
{
    vec3 scattering;
    vec3 opticalDepth;
    float cloudOnlyOpticalDepth;
    vec2 distances;
    float sourceStepState;
};
CloudViewInterval EmptyCloudViewInterval()
{
    return CloudViewInterval(vec3(0.0),vec3(0.0),0.0,vec2(0.0),0.0);
}
#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
CloudViewInterval IntegrateCloudViewRay(vec2 uv, float terminalDistance,vec2 publishedDistances,float publishedStepState)
#else
CloudViewInterval IntegrateCloudViewRay(vec2 uv, float terminalDistance)
#endif
{
    // 重建世界空间视线方向
    vec3 rayDir = AtmosphereWorldDirectionFromUv(uv);

    // 大气空间相机位置（加入地球半径 + 海拔偏移）
    vec3 rayOrigin = -uAtmosphereFrame.planetCenterRelativeToCameraMeters.xyz;

#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
    // 查询沿生产者已发布的占用区间取样，不重新求球壳交点/选择占用端点。
    CloudShellResult shell=CloudShellResult(publishedDistances.x,publishedDistances.y,true);
    int marchSteps=int(CloudViewSourceStepCount(publishedStepState));
    if(marchSteps==0 || any(isnan(publishedDistances)) || any(isinf(publishedDistances)) ||
        shell.tStart<0.0 || shell.tEnd<=shell.tStart || shell.tEnd>terminalDistance) return EmptyCloudViewInterval();
    CloudLightingEnv lightingEnv = EvaluateCloudLightingEnv(rayDir);
    float tRange = shell.tEnd-shell.tStart;
#else
    // 球壳相交：找云层 [tStart, tEnd]
    CloudShellResult shell = IntersectCloudShell(
        rayOrigin, rayDir,
        uCloud.planetBottomRadius,
        uCloud.cloudMinHeight,
        uCloud.cloudMaxHeight
    );

    if (!shell.hit) return EmptyCloudViewInterval();
    shell.tEnd = min(shell.tEnd, terminalDistance);
    if (shell.tEnd <= shell.tStart) return EmptyCloudViewInterval();

    CloudLightingEnv lightingEnv = EvaluateCloudLightingEnv(rayDir);
    // 自适应步数：基于最大步长计算，使增大厚度时采样数同步增加，避免云体被稀释
    float tRange   = shell.tEnd - shell.tStart;
    int   marchSteps = clamp(int(ceil(tRange / MARCH_MAX_STEP_M)), MARCH_STEPS_MIN, MARCH_STEPS_MAX);
#endif
    float stepSize   = tRange / float(marchSteps);

	vec3 inscatter = vec3(0.0);
	vec3 opticalDepth = vec3(0.0);
	float cloudOnlyOpticalDepth = 0.0;
	float intervalStart = 0.0;
	float intervalEnd = 0.0;
	vec3 storedInscatter = vec3(0.0);
	vec3 storedOpticalDepth = vec3(0.0);
	float storedCloudOnlyOpticalDepth = 0.0;
	bool intervalStarted = false;
	bool terminatedByCloudOpacity = false;
    int firstCloudStep=0,lastCloudStep=0;

    for (int i = 0; i < marchSteps; i++)
    {
        // 采样点（步进中点偏移，减少采样位置偏差）
        float t   = shell.tStart + (float(i) + 0.5) * stepSize;
        vec3  pos = rayOrigin + rayDir * t;

		CloudSampleProps cloudMedium = EvaluateCloudSampleProps(pos);
		// Empty samples before the first cloud cell and after the last cloud cell
		// are not part of the cloud replacement interval.  Integrating the whole
		// geometric shell as soon as one cloud sample existed made the result jump
		// from an empty interval to kilometres of separately sampled atmosphere at
		// the silhouette, which appeared as a cyan contour.
		bool cloudPresent = cloudMedium.sigmaTView * stepSize > 1.0e-5;
#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
        // 区间内的空云格仍联合积分基础介质；首尾由原生产者决定。
        cloudPresent=true;
#endif
		if (!intervalStarted && !cloudPresent)
			continue;
		if (!intervalStarted)
		{
			intervalStarted = true;
            firstCloudStep=i;
			intervalStart = max(t - 0.5 * stepSize, shell.tStart);
		}
		vec3 positionRelativeToCamera = pos +
			uAtmosphereFrame.planetCenterRelativeToCameraMeters.xyz;
		float segmentStart = max(t - 0.5 * stepSize, shell.tStart);
		float segmentEnd = min(t + 0.5 * stepSize, shell.tEnd);
#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
        if(i==0) { segmentStart=shell.tStart;intervalStart=shell.tStart; }
        if(i==marchSteps-1) segmentEnd=shell.tEnd;
#endif
		// 云占用区间必须和同一区间内的物理大气、近地高度雾共同积分；
		// composite 随后只替换该区间，不能截断云后的介质。
		AtmosphereMedium atmosphereMedium = EvaluateNearMediaSegmentMedium(
			positionRelativeToCamera, rayDir, segmentStart, segmentEnd);
		float cloudSunOpticalDepth = 0.0;
		vec3 cloudSourceRadiance = EvaluateHPCloudSourceRadiance(
			pos, stepSize, lightingEnv, cloudMedium, cloudSunOpticalDepth);
		float cloudSunTransmittance =
			exp(-min(cloudSunOpticalDepth, 80.0));
		ParticipatingMediaSample medium = EmptyParticipatingMediaSample();
		AddParticipatingMediaSample(medium,
			EvaluateAtmosphereScatteringSourceWithPrimaryCloudTransmittance(
				positionRelativeToCamera, rayDir, atmosphereMedium,
				vec3(cloudSunTransmittance)),
			atmosphereMedium.extinction);
		if (cloudMedium.sigmaTView > 0.0)
		{
			AddParticipatingMediaSample(medium,
				cloudSourceRadiance * cloudMedium.sigmaTView,
				vec3(cloudMedium.sigmaTView));
		}
		float localNear = uLocalMedia.nearMediaDepthRangeAndGrid.x;
		float localFar = uLocalMedia.nearMediaDepthRangeAndGrid.y;
		float localViewDepth = NearMediaViewDepthFromRayDistance(rayDir, t);
		if (localViewDepth >= localNear && localViewDepth <= localFar)
		{
			vec4 localFroxel = SampleParticipatingMediaFroxel(
				localMediaInjection, uv, localViewDepth,
				vec4(0.0, 0.0, localNear, localFar),
				vec4(uLocalMedia.nearMediaDepthRangeAndGrid.zw,
					uLocalMedia.nearMediaSliceHistoryAndVolumeCount.x, 0.0));
			AddParticipatingMediaSample(medium,
				localFroxel.rgb, vec3(localFroxel.a));
		}
#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
        // 观察冻结的步进系数；查询切分不能改变原积分器的系数或步长。
        ObserveCloudViewStep(segmentStart, segmentEnd, medium, inscatter, opticalDepth);
#endif
		IntegrateParticipatingMediaStep(medium, stepSize,
			inscatter, opticalDepth);
		cloudOnlyOpticalDepth += cloudMedium.sigmaTView * stepSize;

		// Snapshot only at a cloud-bearing sample.  Atmosphere inside gaps between
		// cloud cells remains correctly integrated, while atmosphere in a trailing
		// empty part of the shell is discarded by retaining the last snapshot.
		if (cloudPresent)
		{
            lastCloudStep=i;
#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
            intervalEnd=segmentEnd;
#else
			intervalEnd = min(t + 0.5 * stepSize, shell.tEnd);
#endif
			storedInscatter = inscatter;
			storedOpticalDepth = opticalDepth;
			storedCloudOnlyOpticalDepth = cloudOnlyOpticalDepth;
		}

		// 这里只能由云自身的不透明度触发提前终止。若省略后续云段，最终
		// 输出也必须把背景透射率闭合；否则 1% 的残留足以泄漏高动态范围
		// 的太阳附近 Mie 散射，并在低分辨率重建后形成亮带。
		float cloudTransmittance =
			exp(-min(cloudOnlyOpticalDepth, 80.0));
#ifdef VANS_CLOUD_VIEW_OBSERVE_STEP
        if(i==marchSteps-1)
        {
            terminatedByCloudOpacity=(uint(publishedStepState)&256u)!=0u;
            break;
        }
#else
		if (cloudTransmittance < TRANSMIT_CUTOFF)
		{
			terminatedByCloudOpacity = true;
			break;
		}
#endif
    }

    if (!intervalStarted || intervalEnd <= intervalStart || storedCloudOnlyOpticalDepth <= 0.0)
        return EmptyCloudViewInterval();
	if (terminatedByCloudOpacity)
	{
		float missingCloudOpticalDepth = max(
			OPAQUE_OPTICAL_DEPTH - storedCloudOnlyOpticalDepth, 0.0);
		storedOpticalDepth += vec3(missingCloudOpticalDepth);
		storedCloudOnlyOpticalDepth = max(
			storedCloudOnlyOpticalDepth, OPAQUE_OPTICAL_DEPTH);
	}
    return CloudViewInterval(storedInscatter,storedOpticalDepth,
        storedCloudOnlyOpticalDepth,vec2(intervalStart,intervalEnd),float(lastCloudStep-firstCloudStep+1)+(terminatedByCloudOpacity?256.0:0.0));
}
#endif
