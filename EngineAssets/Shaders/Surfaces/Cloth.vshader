#pragma forest surface Cloth
#pragma forest texture2D BaseMap color default(white) semantic(basecolor)
#pragma forest texture2D NormalMap normalTS default(flatNormal) semantic(normal)
#pragma forest texture2D RoughnessMap linear default(white) semantic(roughness)
#pragma forest texture2D AoMap linear default(white) semantic(ao)
#pragma forest texture2D SheenMap mask default(white) semantic(sheenMask)
#pragma forest texture2D FiberMap flow default(none) semantic(fiberDirection)
#pragma forest texture2D OpacityMap mask default(none) semantic(opacity)
#pragma forest color3 albedo 1 1 1 semantic(albedo)
#pragma forest float roughness 1 semantic(roughness)
#pragma forest float ao 1 semantic(ao)
#pragma forest float specularWeight 0.25
#pragma forest color3 sheenColor 1 1 1
#pragma forest float sheenWeight 0.2
#pragma forest float sheenRoughness 0.6
#pragma forest float anisotropy 0
#pragma forest float fiberRotationRadians 0
#pragma forest color3 diffuseTransmittance 0 0 0
#pragma forest enum alphaMode opaque values(opaque,mask)
#pragma forest float alphaCutoff 0.5 range(0,1) semantic(alphaCutoff)
#pragma forest bool doubleSided true semantic(doubleSided)
#pragma forest bool gpuSkinning true group(Geometry)

void Surface(in SurfaceInput i, inout SurfaceData s)
{
    s.ao = clamp(s.ao, 0.0, 1.0);
}
