#pragma forest surface Emissive
#pragma forest hdr3 emissive_color 1 1 1
#pragma forest float emissive_intensity 1 semantic(emissive_intensity)
#pragma forest texture2D EmissionMap color default(white) semantic(emissive)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.emission = emissive_color * SampleEmissionMap(i.uv).rgb;
    s.emissionStrength = emissive_intensity;
    s.normalTS = SampleNormalTS(EmissionMap, i.uv);
}
