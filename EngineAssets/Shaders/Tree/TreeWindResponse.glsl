#ifndef VANS_TREE_WIND_RESPONSE_GLSL
#define VANS_TREE_WIND_RESPONSE_GLSL
// 二次气动载荷在大变形时渐近饱和，始终使用既有烘焙角度/位移预算。
float TreeWindAmplitude(float speed,float referenceSpeed)
{
    float u=max(speed,0.);
    return u*u/(u*u+referenceSpeed*referenceSpeed);
}
#endif
