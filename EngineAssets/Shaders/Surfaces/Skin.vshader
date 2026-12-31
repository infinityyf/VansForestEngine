#pragma forest surface Skin
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D CavityMap mask default(white) semantic(cavity)
#pragma forest texture2D ScatterMask mask default(white) semantic(scatter_mask)
#pragma forest texture2D ThicknessMap linear default(white) semantic(thickness)
#pragma forest skinProfile skinProfile optional
#pragma forest enum skinProfilePreset neutral values(neutral,fair,medium,dark,thin,cinematic,custom)
#pragma forest color3 scatterColor 1 0.34 0.22
#pragma forest float scatterAmount 0.65 range(0,1)
#pragma forest float roughness 0.62 range(0.045,1) semantic(roughness)
#pragma forest float normalStrength 0.35 range(0,2)
#pragma forest float specularScale 1 range(0,4)
#pragma forest float transmissionScale 1 range(0,4)
#pragma forest float primaryRoughnessScale 0.75
#pragma forest float secondaryRoughnessScale 1.75
#pragma forest float skinIor 1.4
#pragma forest float specularLobeMix 0.72
#pragma forest float diffusionRadiusScale 1
#pragma forest float thinnessScale 1
#pragma forest float transmissionDepthScale 1
#pragma forest float ambientScatterScale 0.35
#pragma forest vec3 profileScatterRadius 1 1 1
#pragma forest float boundaryColorBleed 1
#pragma forest int skinProfileLutLayer -1
#pragma forest int skinDebugView 0

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.roughness = clamp(s.roughness, 0.045, 1.0);
}
