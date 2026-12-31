#ifndef VANS_ATMOSPHERE_BACKGROUND_PATH_GLSL
#define VANS_ATMOSPHERE_BACKGROUND_PATH_GLSL

#include "AtmosphereCloudFootprint.glsl"

// Shared background path. The caller declares atmosphereClearAerialScattering
// and includes AtmosphereMediaComposition.glsl before this file.
vec3 SampleClearPhysicalAerialScatteringAt(vec2 uv, float distanceMeters)
{
	if (distanceMeters <= 0.0)
		return vec3(0.0);
	float slice = AtmosphereAerialSliceCoordinate(distanceMeters);
	float sliceCount =
		max(uAtmosphereFrame.aerialPerspectiveParameters.z, 1.0);
	float centeredSlice =
		(slice * (sliceCount - 1.0) + 0.5) / sliceCount;
	return texture(atmosphereClearAerialScattering,
		vec3(uv, centeredSlice)).rgb;
}

// The cloud buffers are quarter resolution. Interval scattering and linear
// transmittance can be reconstructed, but optical depth itself and interval
// depths cannot be interpolated with the
// zero sentinel of an empty texel: doing so pulls the cloud interval toward the
// camera and creates a hard coloured silhouette.  Reconstruct valid neighbours
// separately, retain the bilinear support as coverage, and let the missing
// support resolve to the baseline aerial interval during composition.
void ReconstructCloudInterval(
	vec2 uv,
	float terminalDistance,
	out vec3 cloudScattering,
	out vec3 cloudOpticalDepth,
	out float cloudOnlyOpticalDepth,
	out vec2 cloudDistances,
	out float reconstructionWeight)
{
	cloudScattering = vec3(0.0);
	cloudOpticalDepth = vec3(0.0);
	cloudOnlyOpticalDepth = 0.0;
	cloudDistances = vec2(0.0);
	reconstructionWeight = 0.0;
#ifndef VANS_NO_CLOUDS
	// The cloud system publishes zero density when the layer is disabled.
	// Avoid four depth/optical-depth pairs per background pixel in this case.
	if (CLOUD_PARAM(0).w <= 0.0)
		return;
	vec3 cloudTransmittance = vec3(0.0);
	float cloudOnlyTransmittance = 0.0;
	for (int y = 0; y < 2; ++y)
	{
		for (int x = 0; x < 2; ++x)
		{
            AtmosphereCloudFootprintSample sampleValue = GetAtmosphereCloudFootprintSample(uv,terminalDistance,x,y);
            if (sampleValue.weight <= 0.0) continue;
            ivec2 texel = sampleValue.texel;
            float bilinearWeight = sampleValue.weight;
            vec2 distances = sampleValue.distances;
            vec4 opticalDepth = sampleValue.opticalDepth;
			reconstructionWeight += bilinearWeight;
			cloudScattering += bilinearWeight *
				texelFetch(atmosphereCloudResult, texel, 0).rgb;
			cloudTransmittance += bilinearWeight *
				exp(-min(opticalDepth.rgb, vec3(80.0)));
			cloudOnlyTransmittance += bilinearWeight *
				exp(-min(opticalDepth.a, 80.0));
			cloudDistances += bilinearWeight * distances;
		}
	}
	if (reconstructionWeight <= 1.0e-6)
	{
		reconstructionWeight = 0.0;
		return;
	}
	float inverseWeight = 1.0 / reconstructionWeight;
	cloudScattering *= inverseWeight;
	cloudOpticalDepth = -log(max(
		cloudTransmittance * inverseWeight, vec3(1.0e-6)));
	cloudOnlyOpticalDepth = -log(max(
		cloudOnlyTransmittance * inverseWeight, 1.0e-6));
	cloudDistances *= inverseWeight;
#endif
	reconstructionWeight = clamp(reconstructionWeight, 0.0, 1.0);
}

struct ParticipatingMediaPath
{
	vec3 scattering;
	vec3 opticalDepth;
	float cloudOnlyOpticalDepth;
};

// 云 pass 已在占用区间内联合积分 Physical Atmosphere、Height Fog、
// Local Fog 与云介质。这里用联合云区间替换基础介质的同一段，并继续
// 合成云后的区间。这样场景、水面和天空都遵守同一个 S/T 区间代数。
ParticipatingMediaPath BuildParticipatingMediaPath(
	vec2 uv,
	vec3 rayDirection,
	float terminalDistance,
	vec3 cloudScattering,
	vec3 cloudOpticalDepth,
	float cloudOnlyOpticalDepth,
	vec2 cloudDistances,
	float cloudReconstructionWeight)
{
	ParticipatingMediaPath path;
	path.scattering = vec3(0.0);
	path.opticalDepth = vec3(0.0);
	path.cloudOnlyOpticalDepth = 0.0;
	float cloudEntry = clamp(cloudDistances.x, 0.0, terminalDistance);
	float cloudExit = clamp(cloudDistances.y, 0.0, terminalDistance);
	bool hasCloud = cloudExit > cloudEntry &&
		cloudOnlyOpticalDepth > 1.0e-6 && cloudReconstructionWeight > 1.0e-6;
	if (!hasCloud)
	{
		ExtractBaseMediaInterval(uv, rayDirection, 0.0, terminalDistance,
			path.scattering, path.opticalDepth);
		return path;
	}

	vec3 clearPathScattering;
	vec3 clearPathOpticalDepth;
	ExtractBaseMediaInterval(uv, rayDirection, 0.0, terminalDistance,
		clearPathScattering, clearPathOpticalDepth);

	vec3 cloudyPathScattering = vec3(0.0);
	vec3 cloudyPathOpticalDepth = vec3(0.0);
	vec3 beforeCloudScattering;
	vec3 beforeCloudOpticalDepth;
	ExtractBaseMediaInterval(uv, rayDirection, 0.0, cloudEntry,
		beforeCloudScattering, beforeCloudOpticalDepth);
	ComposeInterval(cloudyPathScattering, cloudyPathOpticalDepth,
		beforeCloudScattering, beforeCloudOpticalDepth);

	ComposeInterval(cloudyPathScattering, cloudyPathOpticalDepth,
		cloudScattering, cloudOpticalDepth);

	vec3 afterCloudScattering;
	vec3 afterCloudOpticalDepth;
	ExtractBaseMediaInterval(uv, rayDirection, cloudExit, terminalDistance,
		afterCloudScattering, afterCloudOpticalDepth);
	ComposeInterval(cloudyPathScattering, cloudyPathOpticalDepth,
		afterCloudScattering, afterCloudOpticalDepth);

	// Bilinear support is sub-pixel cloud coverage. Blend complete radiative
	// paths in (S,T), never in optical depth, so an uncovered edge keeps the
	// full clear-air path while a covered edge replaces exactly the occupied interval.
	path.scattering = mix(clearPathScattering,
		cloudyPathScattering, cloudReconstructionWeight);
	path.opticalDepth = -log(max(mix(
		exp(-min(clearPathOpticalDepth, vec3(80.0))),
		exp(-min(cloudyPathOpticalDepth, vec3(80.0))),
		cloudReconstructionWeight), vec3(1.0e-6)));
	path.cloudOnlyOpticalDepth = -log(max(mix(
		1.0, exp(-min(cloudOnlyOpticalDepth, 80.0)),
		cloudReconstructionWeight), 1.0e-6));

	return path;
}

#endif
