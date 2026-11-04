#ifndef VANS_TRANSPARENCY_PROJECTIVE_RAY_GLSL
#define VANS_TRANSPARENCY_PROJECTIVE_RAY_GLSL
// Vulkan 齐次视锥：-w<=x,y<=w，0<=z<=w；在除以 w 前裁剪真实射线距离。
bool TransparencyClipProjectiveRay(vec4 origin,vec4 direction,inout float minimumDistance,inout float maximumDistance)
{
    bool valid=!any(isnan(origin)) && !any(isinf(origin)) &&
        !any(isnan(direction)) && !any(isinf(direction));
    for(int plane=0;plane<6;++plane)
    {
        float a,b;
        if(plane<4)
        {
            int axis=plane/2;float sign=(plane&1)==0 ? 1.0 : -1.0;
            a=origin.w+sign*origin[axis];b=direction.w+sign*direction[axis];
        }
        else if(plane==4){a=origin.z;b=direction.z;}
        else{a=origin.w-origin.z;b=direction.w-direction.z;}
        if(b==0.0)valid=valid && a>=0.0;
        else if(b>0.0)minimumDistance=max(minimumDistance,-a/b);
        else maximumDistance=min(maximumDistance,-a/b);
    }
    return valid && minimumDistance<maximumDistance;
}
#endif
