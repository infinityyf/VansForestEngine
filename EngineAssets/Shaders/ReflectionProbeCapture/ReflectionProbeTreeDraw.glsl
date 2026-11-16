layout(push_constant) uniform ReflectionTreeDraw
{
    vec4 anchorRadius;
    vec4 atlasLayout;
    ivec4 material; // material index, leaf alpha test
} treeDraw;
