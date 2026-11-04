#ifndef VANS_TRANSPARENCY_MOTION_MATH_GLSL
#define VANS_TRANSPARENCY_MOTION_MATH_GLSL
#include "../Common/MotionVector.glsl"
#include "TransparencyRecordLayout.h"
bool TransparencyMotionClipsValid(vec4 currentClip,vec4 previousClip,vec2 confidence)
{
    return confidence.x>=1.0-1.0e-6 && currentClip.w>1.0e-6 && previousClip.w>1.0e-6 &&
        !any(isnan(currentClip)) && !any(isinf(currentClip)) && !any(isnan(previousClip)) && !any(isinf(previousClip)) &&
        all(lessThanEqual(abs(VansMotionVectorFromClip(currentClip,previousClip)),vec2(65504.0)));
}
vec2 TransparencyMotionFromClips(vec4 currentClip,vec4 previousClip,vec2 confidence)
{ return TransparencyMotionClipsValid(currentClip,previousClip,confidence) ? VansMotionVectorFromClip(currentClip,previousClip) : vec2(0.0); }
uint TransparencyMotionPolicyFromClips(vec4 currentClip,vec4 previousClip,vec2 confidence)
{
    return (TransparencyMotionClipsValid(currentClip,previousClip,confidence) ? VANS_TRANSPARENCY_MOTION_VALID : 0u)|
        (confidence.y>1.0e-6 ? VANS_TRANSPARENCY_MOTION_UNSTABLE : 0u);
}
#endif
