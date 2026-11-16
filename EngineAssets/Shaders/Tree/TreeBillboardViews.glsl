#ifndef FOREST_TREE_BILLBOARD_VIEWS_GLSL
#define FOREST_TREE_BILLBOARD_VIEWS_GLSL
const uint TreeBillboardViewCount=42u;

const float TreeBillboardDiagonal = 0.7071067812;
const vec2 TreeBillboardAzimuths[8] = vec2[](
    vec2(0, 1), vec2(TreeBillboardDiagonal, TreeBillboardDiagonal),
    vec2(1, 0), vec2(TreeBillboardDiagonal, -TreeBillboardDiagonal),
    vec2(0, -1), vec2(-TreeBillboardDiagonal, -TreeBillboardDiagonal),
    vec2(-1, 0), vec2(-TreeBillboardDiagonal, TreeBillboardDiagonal));
// 每行保存俯仰角的 sin 和 cos，对应离线公告板的 -60、-30、0、30、60 度。
const vec2 TreeBillboardElevations[5] = vec2[](
    vec2(-0.8660254038, 0.5), vec2(-0.5, 0.8660254038), vec2(0, 1),
    vec2(0.5, 0.8660254038), vec2(0.8660254038, 0.5));

mat3 TreeBillboardBasis(vec3 direction)
{
    vec3 reference=abs(direction.y)>.99?vec3(0,0,1):vec3(0,1,0);
    vec3 right=normalize(cross(reference,direction));return mat3(right,cross(direction,right),direction);
}
vec3 TreeBillboardDirection(uint tile)
{
    if (tile >= 40u) return vec3(0, tile == 40u ? 1.0 : -1.0, 0);
    vec2 elevation = TreeBillboardElevations[tile / 8u];
    vec2 horizontal = TreeBillboardAzimuths[tile % 8u] * elevation.y;
    return vec3(horizontal.x, elevation.x, horizontal.y);
}
uint TreeBillboardSelectView(vec3 direction,uint previous)
{
    const float sin15 = 0.2588190451;
    const float sin75 = 0.9659258263;
    const float tan22_5 = 0.4142135624;
    float y = direction.y;
    uint tile;
    if (abs(y) > sin75)
        tile = y > 0.0 ? 40u : 41u;
    else
    {
        uint row = uint(y >= -TreeBillboardDiagonal) + uint(y >= -sin15) +
            uint(y >= sin15) + uint(y >= TreeBillboardDiagonal);
        // 方位角的八个扇区由与坐标轴夹角 22.5 度的直线分隔。
        bool negativeX = direction.x < 0.0;
        bool negativeZ = direction.z < 0.0;
        bool reversed = negativeX != negativeZ;
        uint quadrant = negativeX ? (negativeZ ? 4u : 6u) : (negativeZ ? 2u : 0u);
        float x = abs(direction.x);
        float z = abs(direction.z);
        uint sector = reversed
            ? (x <= z * tan22_5 ? 2u : (z < x * tan22_5 ? 0u : 1u))
            : (x < z * tan22_5 ? 0u : (z <= x * tan22_5 ? 2u : 1u));
        tile = row * 8u + ((quadrant + sector) % 8u);
    }
    // Cosine hysteresis is continuous across the azimuth seam and both pole cells.
    if(previous<TreeBillboardViewCount && tile!=previous &&
       dot(direction,TreeBillboardDirection(previous))+.025>dot(direction,TreeBillboardDirection(tile)))return previous;
    return tile;
}
#endif
