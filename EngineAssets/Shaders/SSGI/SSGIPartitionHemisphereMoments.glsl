#if SSGI_RECONSTRUCT_GROUP_SIZE_X * SSGI_RECONSTRUCT_GROUP_SIZE_Y != 128
#error Hemisphere moments require a 128-lane reconstruction workgroup
#endif

// The 16x8 workgroup evaluates four common anchors. Their directions are
// constant here, while only the receiver shading normal differs per pixel.
const uint HEMISPHERE_RANGE_COUNT = 8u;
const uint HEMISPHERE_RANGE_LANES = 16u;
shared vec4 hemisphereNormal[128];
shared vec3 hemisphereMinimum[8], hemisphereMaximum[8];
shared vec4 hemisphereFrontDirection[3][33], hemisphereMixedMeasure[32];
shared vec4 hemisphereMoment[5][3];
shared bool hemisphereUniformSignal;
shared uint hemisphereMixedDirections;

void SSGI_BuildHemisphereMoments(uint lane)
{
    if (lane < HEMISPHERE_RANGE_COUNT)
    {
        vec3 lower = vec3(2.0), upper = vec3(-2.0);
        for (uint i = 0u; i < HEMISPHERE_RANGE_LANES; ++i)
        {
            vec4 n = hemisphereNormal[i * HEMISPHERE_RANGE_COUNT + lane];
            lower = min(lower, n.w > 0.0 ? n.xyz : vec3(2.0));
            upper = max(upper, n.w > 0.0 ? n.xyz : vec3(-2.0));
        }
        hemisphereMinimum[lane] = lower;
        hemisphereMaximum[lane] = upper;
    }
    barrier();

    if (lane < 31u)
    {
        vec3 lower = hemisphereMinimum[0], upper = hemisphereMaximum[0];
        for (uint range = 1u; range < HEMISPHERE_RANGE_COUNT; ++range)
        {
            lower = min(lower, hemisphereMinimum[range]);
            upper = max(upper, hemisphereMaximum[range]);
        }
        vec3 center = 0.5 * (lower + upper);
        vec3 extent = max(vec3(0.0), 0.5 * (upper - lower));
        vec4 x = partitionX[lane], y = partitionY[lane], z = partitionZ[lane];
        vec4 midpoint = x * center.x + y * center.y + z * center.z;
        vec4 radius = abs(x) * extent.x + abs(y) * extent.y + abs(z) * extent.z;
        const vec4 margin = vec4(1e-5);
        vec4 area = partitionArea[lane];
        vec4 front = mix(vec4(0.0), area, greaterThan(midpoint - radius, margin));
        vec4 mixed = mix(vec4(0.0), area, greaterThanEqual(midpoint + radius, -margin)) - front;
        hemisphereFrontDirection[0][lane] = x * front;
        hemisphereFrontDirection[1][lane] = y * front;
        hemisphereFrontDirection[2][lane] = z * front;
        hemisphereMixedMeasure[lane] = mixed;
        if (any(greaterThan(mixed, vec4(0.0))))
            atomicOr(hemisphereMixedDirections, 1u << lane);
    }
    if (lane == 31u)
    {
        hemisphereFrontDirection[0][lane] = vec4(0.0);
        hemisphereFrontDirection[1][lane] = vec4(0.0);
        hemisphereFrontDirection[2][lane] = vec4(0.0);
    }
    barrier();

    if (lane < 15u)
    {
        uint field = lane / 3u;
        uint axis = lane % 3u;
        vec4 first = vec4(0.0), second = vec4(0.0);
        vec4 third = vec4(0.0), fourth = vec4(0.0);
        for (uint direction = 0u; direction < 32u; direction += 4u)
        {
            vec4 a = field == 3u ? vec4(1.0) : partitionIntegrand[field][direction];
            vec4 b = field == 3u ? vec4(1.0) : partitionIntegrand[field][direction + 1u];
            vec4 c = field == 3u ? vec4(1.0) : partitionIntegrand[field][direction + 2u];
            vec4 d = field == 3u ? vec4(1.0) : partitionIntegrand[field][direction + 3u];
            first += hemisphereFrontDirection[axis][direction] * a;
            second += hemisphereFrontDirection[axis][direction + 1u] * b;
            third += hemisphereFrontDirection[axis][direction + 2u] * c;
            fourth += hemisphereFrontDirection[axis][direction + 3u] * d;
        }
        hemisphereMoment[field][axis] = (first + second) + (third + fourth);
    }
    barrier();
}

vec4 SSGI_ReadHemisphereMoment(uint field, vec3 normal)
{
    return normal.x * hemisphereMoment[field][0] + normal.y * hemisphereMoment[field][1] +
        normal.z * hemisphereMoment[field][2];
}

