#pragma forest surface PBREmissive
#pragma forest color3 albedo 1 1 1 semantic(albedo)
#pragma forest float metallic 1 range(0,1) semantic(metallic)
#pragma forest float roughness 1 range(0,1) semantic(roughness)
#pragma forest float ao 1 range(0,1) semantic(ao)
#pragma forest float specular 0.5 range(0,1) semantic(specular)
#pragma forest bool metallicGreenIsSpecular false semantic(metallicGreenIsSpecular)
#pragma forest bool doubleSided false semantic(doubleSided)
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D MetalMap linear default(black) semantic(metallic)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest float emissive_intensity 1 semantic(emissive_intensity)
#pragma forest texture2D EmissionMap color default(black) semantic(emissive)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    vec4 metal = SampleMetalMap(i.uv);
    s.baseColor = albedo * SampleBaseMap(i.uv).rgb;
    s.normalTS = SampleNormalTS(NormalMap, i.uv);
    s.metallic = metallic * metal.r;
    s.specular = clamp(specular * (metallicGreenIsSpecular ? metal.g : 1.0), 0.0, 1.0);
    s.roughness = roughness * SampleRoughnessMap(i.uv).r;
    s.ao = ao;
    s.emission = SampleEmissionMap(i.uv).rgb;
    s.emissionStrength = emissive_intensity;
}
