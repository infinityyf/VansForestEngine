#ifndef VANS_SKELETAL_SKINNING_GLSL
#define VANS_SKELETAL_SKINNING_GLSL

layout(std430, set = 3, binding = 0) readonly buffer VansSkinningBoneIDBuffer
{
    ivec4 boneIDs[];
} vansSkinningBoneIDs;

layout(std430, set = 3, binding = 1) readonly buffer VansSkinningCurrentBoneMatrixBuffer
{
    mat4 boneMatrices[];
} vansSkinningCurrentBones;

layout(std430, set = 3, binding = 2) readonly buffer VansSkinningBoneWeightBuffer
{
    vec4 weights[];
} vansSkinningWeights;

layout(std430, set = 3, binding = 3) readonly buffer VansSkinningPreviousBoneMatrixBuffer
{
    mat4 boneMatrices[];
} vansSkinningPreviousBones;

mat4 VansBuildCurrentSkinMatrix()
{
    mat4 skinMatrix = mat4(0.0);
    uint row = uint(gl_VertexIndex);
    for (int group = 0; group < 2; ++group)
    {
        ivec4 ids = vansSkinningBoneIDs.boneIDs[row];
        vec4 weights = vansSkinningWeights.weights[row];
        uint offset = uint(ids.x) >> 8;
        ids.x &= 255;
        for (int i = 0; i < 4; ++i)
            if (weights[i] != 0.0)
                skinMatrix += weights[i] * vansSkinningCurrentBones.boneMatrices[ids[i]];
        if (offset == 0u) break;
        row += offset;
    }
	return skinMatrix;
}

mat4 VansBuildPreviousSkinMatrix()
{
    mat4 skinMatrix = mat4(0.0);
    uint row = uint(gl_VertexIndex);
    for (int group = 0; group < 2; ++group)
    {
        ivec4 ids = vansSkinningBoneIDs.boneIDs[row];
        vec4 weights = vansSkinningWeights.weights[row];
        uint offset = uint(ids.x) >> 8;
        ids.x &= 255;
        for (int i = 0; i < 4; ++i)
            if (weights[i] != 0.0)
                skinMatrix += weights[i] * vansSkinningPreviousBones.boneMatrices[ids[i]];
        if (offset == 0u) break;
        row += offset;
    }
	return skinMatrix;
}

#endif
