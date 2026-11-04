#ifndef FOREST_TREE_BILLBOARD_VIEWS_GLSL
#define FOREST_TREE_BILLBOARD_VIEWS_GLSL
const uint TreeBillboardViewCount=42u;
mat3 TreeBillboardBasis(vec3 direction)
{
    vec3 reference=abs(direction.y)>.99?vec3(0,0,1):vec3(0,1,0);
    vec3 right=normalize(cross(reference,direction));return mat3(right,cross(direction,right),direction);
}
vec3 TreeBillboardDirection(uint tile)
{
    if(tile>=40u)return vec3(0,tile==40u?1.:-1.,0);
    float a=float(tile%8u)*6.283185307/8.,e=radians(-60.+30.*float(tile/8u));
    return vec3(sin(a)*cos(e),sin(e),cos(a)*cos(e));
}
uint TreeBillboardSelectView(vec3 direction,uint previous)
{
    float elevation=degrees(asin(clamp(direction.y,-1.,1.)));
    uint tile;
    if(abs(elevation)>75.)tile=40u+(elevation>0.?0u:1u);
    else {
        uint azimuth=uint(floor(mod(atan(direction.x,direction.z)+6.283185307,6.283185307)/6.283185307*8.+.5))%8u;
        uint row=uint(clamp(floor((elevation+90.)/30.-.5),0.,4.));tile=row*8u+azimuth;
    }
    // Cosine hysteresis is continuous across the azimuth seam and both pole cells.
    if(previous<TreeBillboardViewCount && tile!=previous &&
       dot(direction,TreeBillboardDirection(previous))+.025>dot(direction,TreeBillboardDirection(tile)))return previous;
    return tile;
}
#endif
