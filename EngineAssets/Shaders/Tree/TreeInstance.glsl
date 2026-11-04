#ifndef FOREST_TREE_INSTANCE_GLSL
#define FOREST_TREE_INSTANCE_GLSL
struct TreeInstanceGPU
{
    mat4 modelMatrix;
    vec4 boundsSphere;
    vec4 staticBoundsSphere;
    uint speciesIndex,regionIndex,randomSeed,padding;
};
#endif
