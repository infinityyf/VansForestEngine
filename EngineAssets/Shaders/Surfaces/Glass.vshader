#pragma forest surface Glass
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D ThicknessMap linear default(white) semantic(thickness)
#pragma forest texture2D ReflectionMap linear default(white) semantic(reflection)
#pragma forest texture2D EmissionMap color default(none) semantic(emissive)
#pragma forest color3 albedo 1 1 1 semantic(albedo)
#pragma forest bool doubleSided false semantic(doubleSided)
#pragma forest float alphaCoverage 1 range(0,1)
#pragma forest float roughness 0.02 range(0,1) semantic(roughness)
#pragma forest float transmission 1 range(0,1)
#pragma forest float ior 1.5
#pragma forest float thickness 0.01
#pragma forest color3 attenuationColor 1 1 1
#pragma forest float attenuationDistance 0
#pragma forest float normalScale 1 semantic(normalScale)
#pragma forest float refractionStrength 1 range(0,1)
#pragma forest float reflectionStrength 1 range(0,1)
#pragma forest int refractionMode 1 range(0,2)
#pragma forest color3 scatteringColor 1 1 1
#pragma forest float scatteringStrength 0
#pragma forest enum specularMode ior values(ior,parameter)
#pragma forest float specular 0.5 range(0,1) semantic(specular)
#pragma forest bool reflectionGreenIsSpecular false
#pragma forest bool unlit false
#pragma forest hdr3 emissiveColor 1 1 1
#pragma forest float emissive_intensity 0 semantic(emissive_intensity)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.baseColor *= max(albedo, vec3(0.0));
    s.opacity *= clamp(alphaCoverage, 0.0, 1.0);
}
