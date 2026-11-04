#ifndef VANS_TRANSPARENCY_SCREEN_RAY_GLSL
#define VANS_TRANSPARENCY_SCREEN_RAY_GLSL
// 沿投影线的 mip0 cell 边界遍历；世界交点由几何平面求解，不能线性插值 view depth。
struct TransparencyScreenRay
{
    vec2 origin;
    vec2 direction;
    ivec2 size;
    ivec2 pixel;
    ivec2 step;
    vec2 nextBoundary;
    vec2 inverseDirection;
    float begin;
    float end;
    bool valid;
};
TransparencyScreenRay TransparencyBeginScreenRay(vec2 startUV,vec2 endUV,ivec2 size)
{
    TransparencyScreenRay ray;
    ray.origin=startUV*vec2(size);ray.direction=(endUV-startUV)*vec2(size);
    ray.size=size;ray.begin=0.0;ray.end=1.0;ray.valid=true;
    for(int axis=0;axis<2;++axis)
    {
        float origin=ray.origin[axis],direction=ray.direction[axis];
        if(abs(direction)<1e-8)
        {if(origin<0.0 || origin>=float(size[axis]))ray.valid=false;}
        else
        {
            float a=-origin/direction,b=(float(size[axis])-origin)/direction;
            ray.begin=max(ray.begin,min(a,b));ray.end=min(ray.end,max(a,b));
        }
    }
    ray.valid=ray.valid && ray.begin<=ray.end && !any(isnan(ray.direction)) && !any(isinf(ray.direction));
    vec2 entry=ray.origin+ray.direction*ray.begin;
    ray.pixel=ivec2(floor(entry));
    for(int axis=0;axis<2;++axis)if(ray.direction[axis]<0.0 && entry[axis]==floor(entry[axis]))--ray.pixel[axis];
    ray.pixel=clamp(ray.pixel,ivec2(0),size-1);
    ray.step=ivec2(sign(ray.direction));
    for(int axis=0;axis<2;++axis)
    {
        float d=ray.direction[axis];
        ray.inverseDirection[axis]=abs(d)<1e-8 ? 0.0 : 1.0/d;
        float boundary=float(ray.pixel[axis])+(d>0.0?1.0:0.0);
        ray.nextBoundary[axis]=abs(d)<1e-8 ? 1e30 : max(ray.begin,(boundary-ray.origin[axis])*ray.inverseDirection[axis]);
    }
    return ray;
}
void TransparencyAdvanceScreenRay(inout TransparencyScreenRay ray)
{
    float next=min(ray.nextBoundary.x,ray.nextBoundary.y);
    if(next>ray.end){ray.valid=false;return;}
    bvec2 cross=lessThanEqual(ray.nextBoundary,vec2(next));
    for(int axis=0;axis<2;++axis)if(cross[axis])
    {
        ray.pixel[axis]+=ray.step[axis];
        float boundary=float(ray.pixel[axis])+(ray.step[axis]>0?1.0:0.0);
        ray.nextBoundary[axis]=(boundary-ray.origin[axis])*ray.inverseDirection[axis];
    }
    ray.begin=next;
    if(any(lessThan(ray.pixel,ivec2(0))) || any(greaterThanEqual(ray.pixel,ray.size)))ray.valid=false;
}
ivec2 TransparencyScreenRayOwnerPixel(vec2 position,TransparencyScreenRay ray)
{
    ivec2 pixel=ivec2(floor(position));
    for(int axis=0;axis<2;++axis)if(ray.step[axis]<0 && position[axis]==floor(position[axis]))--pixel[axis];
    return clamp(pixel,ivec2(0),ray.size-1);
}
#endif
