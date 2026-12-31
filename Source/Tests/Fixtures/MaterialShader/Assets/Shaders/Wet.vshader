#pragma forest surface PBR
#pragma forest texture2D Detail linear default(white)
#pragma forest float Wetness 0.4 range(0,1)
#pragma forest color3 albedo 1 1 1 semantic(albedo)
#pragma forest float metallic 0 range(0,1) semantic(metallic)
#pragma forest float roughness 0.5 range(0,1) semantic(roughness)
#pragma forest float ao 1 range(0,1) semantic(ao)
#pragma forest float specular 0.5 range(0,1) semantic(specular)
#pragma forest bool metallicGreenIsSpecular false semantic(metallicGreenIsSpecular)
#pragma forest bool doubleSided false semantic(doubleSided)
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D MetalMap linear default(black) semantic(metallic)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D AoMap linear default(white) semantic(ao)
#pragma forest bool alphaTest false semantic(alphaTest)
#pragma forest float alphaCutoff 0.5 range(0,1) semantic(alphaCutoff)
#pragma forest bool subsurfaceTexture false semantic(subsurfaceTexture)
#pragma forest bool edgeRefraction false semantic(edgeRefraction)
#pragma forest bool refractionGlitch false semantic(refractionGlitch)
#pragma forest color3 leafSubsurfaceColor 0.70 1.00 0.32 group(Leaf)
#pragma forest float leafTransmission 0.75 group(Leaf)
#pragma forest float leafWrap 0.50 group(Leaf)
#pragma forest float leafScatterRoughness 0.60 group(Leaf)
#pragma forest float leafSpecularScale 0.45 group(Leaf)
#pragma forest float leafAlphaClip 0.50 range(0,1) group(Leaf)

float Coverage(in CoverageInput i)
{
    if (!alphaTest) return 1.0;
    return SampleBaseMap(i.uv).a - alphaCutoff;
}

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    vec4 metal = SampleMetalMap(i.uv);
    s.baseColor = albedo * SampleBaseMap(i.uv).rgb * SampleDetail(i.uv).rrr;
    s.normalTS = SampleNormalTS(NormalMap, i.uv);
    s.metallic = metallic * metal.r;
    s.specular = clamp(specular * (metallicGreenIsSpecular ? metal.g : 1.0), 0.0, 1.0);
    s.roughness = roughness * SampleRoughnessMap(i.uv).r;
    s.roughness = mix(s.roughness, 0.06, Wetness);
    s.baseColor *= mix(vec3(1.0,0.1,0.1), vec3(0.04,0.3,1.0), Wetness);
    s.ao = ao * SampleAoMap(i.uv).r;
}
