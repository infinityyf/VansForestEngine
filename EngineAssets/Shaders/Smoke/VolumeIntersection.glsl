#ifndef VANS_VOLUME_INTERSECTION
#define VANS_VOLUME_INTERSECTION
bool VolumeBoundsSegment(mat4 toLocal, vec3 rayOrigin, vec3 rayDirection, vec3 lower, vec3 upper,
    inout float lo, inout float hi)
{
    vec3 o=(toLocal*vec4(rayOrigin,1)).xyz;
    vec3 d=mat3(toLocal)*rayDirection;
    for (int axis=0;axis<3;++axis)
    {
        if (abs(d[axis])<1e-8)
        {
            if (o[axis]<lower[axis] || o[axis]>upper[axis]) return false;
            continue;
        }
        float a=(lower[axis]-o[axis])/d[axis], b=(upper[axis]-o[axis])/d[axis];
        lo=max(lo,min(a,b));
        hi=min(hi,max(a,b));
        if (hi<=lo) return false;
    }
    return hi>lo;
}
bool VolumeSegment(mat4 toLocal, vec3 rayOrigin, vec3 rayDirection, inout float lo, inout float hi)
{
    return VolumeBoundsSegment(toLocal,rayOrigin,rayDirection,vec3(-.5),vec3(.5),lo,hi);
}
#endif
