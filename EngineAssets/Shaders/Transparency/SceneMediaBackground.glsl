#include "../Common/CameraData.glsl"
#include "../BRDF/ReflectionProbeDebug.glsl"
#include "../Atmosphere/AtmosphereCommon.glsl"
#include "../Atmosphere/AtmosphereViewCommon.glsl"
#include "../Atmosphere/AtmosphereMediaComposition.glsl"
#include "../Water/water_screen_common.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 1, binding = 5) uniform sampler2D rawOpaqueSceneColor;
layout(set = 1, binding = 6) uniform sampler2D atmosphereSceneDepth;
layout(set = 1, binding = 7, rgba16f) uniform writeonly image2D atmosphereSceneColorOutput;
layout(set = 1, binding = 8) uniform sampler2D atmosphereWaterNormal;
layout(set = 1, binding = 9) uniform sampler2D atmosphereWaterPositionDepth;
layout(set = 1, binding = 11) uniform sampler3D atmosphereClearAerialScattering;

#include "../Atmosphere/AtmosphereBackgroundPath.glsl"

void BackgroundRay(ivec2 pixel, vec2 uv, out vec3 rayDirection, out float terminalDistance, out bool hasSurface)
{
    float deviceDepth = texelFetch(atmosphereSceneDepth, pixel, 0).r;
    bool hasOpaqueSurface = AtmosphereHasSurfaceDepth(deviceDepth);
    hasSurface = false;
    rayDirection = AtmosphereWorldDirectionFromUv(uv);
    terminalDistance =
        uAtmosphereFrame.cameraWorldMetersAndMaxDistance.w;
    if (hasOpaqueSurface)
    {
        vec3 worldPosition = CameraWorldPositionFromDeviceDepth(
            uv, deviceDepth);
        vec3 cameraToSurface = worldPosition - cameraPosition.xyz;
		terminalDistance = length(cameraToSurface);
		if (terminalDistance > 1.0e-5)
			rayDirection = cameraToSurface / terminalDistance;
		hasSurface = true;
    }
#ifndef VANS_NO_WATER
	if (uAtmosphereFrame.atmosphereSurfaceCompositionFlags.x != 0u)
	{
		vec4 waterNormal = texelFetch(atmosphereWaterNormal, pixel, 0);
		vec4 waterSurface = texelFetch(atmosphereWaterPositionDepth, pixel, 0);
		if (WaterSurfaceValid(waterNormal, waterSurface))
		{
			vec3 cameraToWater = waterSurface.xyz - cameraPosition.xyz;
			float waterDistance = length(cameraToWater);
			if (waterDistance > 1.0e-5 &&
				(!hasSurface || waterDistance < terminalDistance))
			{
				terminalDistance = waterDistance;
				rayDirection = cameraToWater / waterDistance;
				hasSurface = true;
			}
		}
	}
#endif
}

#if defined(VANS_SVT_INTEGRATE) || defined(VANS_SVT_RESOLVE)
#include "../Smoke/VolumeScreen.glsl"
#endif

#ifndef VANS_SVT_INTEGRATE
void main()
{
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    ivec2 extent = imageSize(atmosphereSceneColorOutput);
    if (any(greaterThanEqual(pixel, extent)))
        return;
    // 独立反射诊断仍写入正常合成目标，但不叠加天空背景、雾或体积云。
    if (ReflectionProbeIsIsolatedDebugView())
    {
        imageStore(atmosphereSceneColorOutput, pixel, texelFetch(rawOpaqueSceneColor, pixel, 0));
        return;
    }
    vec2 uv = (vec2(pixel) + 0.5) / vec2(extent);
    vec3 rayDirection;
    float terminalDistance;
    bool hasSurface;
    BackgroundRay(pixel, uv, rayDirection, terminalDistance, hasSurface);
	vec3 cloudScattering;
	vec3 cloudOpticalDepth;
	float cloudOnlyOpticalDepth;
	vec2 cloudDistances;
	float cloudReconstructionWeight;
	ReconstructCloudInterval(uv, terminalDistance,
		cloudScattering, cloudOpticalDepth,
		cloudOnlyOpticalDepth, cloudDistances, cloudReconstructionWeight);
    ParticipatingMediaPath path;
#ifdef VANS_SVT_RESOLVE
    // Exact interval splits are required when clouds occupy part of this ray.
    bool cloud = cloudReconstructionWeight > 1.e-6 && cloudOnlyOpticalDepth > 1.e-6 &&
        min(cloudDistances.y,terminalDistance) > max(cloudDistances.x,0.0);
    if (cloud || !ResolveVolumeScreen(uv,rayDirection,terminalDistance,path))
#endif
    {
        path = BuildParticipatingMediaPath(
            uv, rayDirection, terminalDistance,
            cloudScattering, cloudOpticalDepth, cloudOnlyOpticalDepth,
            cloudDistances, cloudReconstructionWeight);
    }

	vec3 result;
	if (hasSurface)
	{
		vec3 rawRadiance = texture(rawOpaqueSceneColor, uv).rgb;
		result = path.scattering +
			exp(-min(path.opticalDepth, vec3(80.0))) * rawRadiance;
	}
	else
	{
		vec3 physicalSky = SampleAtmosphereSkyRadiance(rayDirection);
		vec3 clearPhysicalScattering =
			SampleClearPhysicalAerialScatteringAt(uv, terminalDistance);
		vec3 clearPhysicalOpticalDepth =
			SampleFarAerialOpticalDepthAt(uv, terminalDistance);
		vec3 clearPhysicalTransmittance =
			exp(-min(clearPhysicalOpticalDepth, vec3(80.0)));
		// SkyView 与清空 Aerial 使用同一个物理大气源项。只以这组同基准
		// 数据反解大气边界辐射，再交给实际含云/近场介质路径重组；不能用
		// 已受云影调制的 Aerial 做减法，否则会把被遮住的太阳晕恢复出来。
		vec3 skyEndpointRadiance = max(
			physicalSky - clearPhysicalScattering, vec3(0.0)) /
			max(clearPhysicalTransmittance, vec3(1.0e-5));
		result = path.scattering +
			exp(-min(path.opticalDepth, vec3(80.0))) * skyEndpointRadiance;
		for (uint bodyIndex = 0u; bodyIndex < 2u; ++bodyIndex)
		{
			vec3 disk = EvaluateAtmosphereCelestialDiskAtPosition(
				bodyIndex, vec3(0.0), rayDirection);
			float occlusionStrength = max(
				uAtmosphereFrame.atmosphereCelestialBodies[bodyIndex].diskParameters.w,
				0.0);
			vec3 diskOpticalDepth = max(path.opticalDepth +
				vec3(path.cloudOnlyOpticalDepth *
					(occlusionStrength - 1.0)), vec3(0.0));
			result += exp(-min(diskOpticalDepth, vec3(80.0))) * disk;
		}
	}
    imageStore(atmosphereSceneColorOutput, pixel, vec4(max(result, vec3(0.0)), 1.0));
}


#endif
