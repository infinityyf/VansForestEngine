#ifndef VANS_SMOKE_DENSITY
#define VANS_SMOKE_DENSITY

// 连续值噪声，四个横向格点并行哈希。坐标依附烟团或局部雾区，绝不依附相机。
vec4 SmokeLattice(uvec4 v)
{
    v ^= v >> 16u;
    v *= 0x7feb352du;
    v ^= v >> 15u;
    v *= 0x846ca68bu;
    return vec4(v >> 8u) * (1.0 / 16777216.0);
}

float SmokeNoise(vec3 p)
{
    const uint dy = 1619u, dz = 31337u;
    uvec3 cell = uvec3(ivec3(floor(p)));
    uvec4 corners = cell.x + dy*cell.y + dz*cell.z + uvec4(0,1,dy,dy+1u);
    vec3 f = fract(p);
    f = f*f*(3.0-2.0*f);
    vec4 v = mix(SmokeLattice(corners), SmokeLattice(corners+dz), f.z);
    vec2 a = mix(v.xz,v.yw,f.x);
    return mix(a.x,a.y,f.y);
}

float SmokeDensity(vec3 meters, vec4 phase, float scale, float strength)
{
    if (strength <= 0.0) return 1.0;
    vec3 p = (meters-phase.xyz) / max(scale, .01);
    // 主频平移，细节绕局部偏移作周期扰动。保持平均消光接近基础密度。
    vec2 roll = vec2(cos(phase.w),sin(phase.w));
    float large = SmokeNoise(p);
    vec3 warped = p.yzx*2.13 + vec3(roll,roll.x*roll.y)*.56 + (large-.5);
    float billow = .68*large + .32*SmokeNoise(warped);
    return mix(1.0, 2.0*smoothstep(.26,.74,billow), strength);
}

float ParticleRadialDensity(float axialDistance,
    float perpendicularDistance, float radius, float edgeSoftness)
{
    float normalizedRadius = sqrt(
        perpendicularDistance * perpendicularDistance +
        axialDistance * axialDistance) / max(radius, 1.0e-5);
    if (edgeSoftness <= 1.0e-5)
        return normalizedRadius < 1.0 ? 1.0 : 0.0;
    float edgeStart = max(1.0 - edgeSoftness, 0.0);
    return 1.0 - smoothstep(edgeStart, 1.0, normalizedRadius);
}
#endif
