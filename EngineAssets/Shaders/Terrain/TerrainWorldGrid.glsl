#include "TerrainWorldGrid.h"

layout(set = 1, binding = 0) uniform sampler2D heightMap;
layout(push_constant) uniform TerrainWorldShadowPC
{
    mat4 viewProjection;
    vec4 terrain; // World size, height scale, height offset
} pc;

#ifdef TERRAIN_WORLD_GRID_COLOR
layout(location = 0) out vec2 terrainUV;
layout(location = 1) out vec3 worldPosition;
#endif

void main()
{
    const uvec2 offsets[6] = uvec2[](uvec2(0, 0), uvec2(0, 1), uvec2(1, 0),
        uvec2(1, 0), uvec2(0, 1), uvec2(1, 1));
    uint vertex = uint(gl_VertexIndex);
    uint cell = vertex / 6u;
    uint patchIndex = uint(gl_InstanceIndex);
    const uint cells = uint(TERRAIN_WORLD_GRID_CELL_AXIS);
    const uint patches = uint(TERRAIN_WORLD_GRID_PATCH_AXIS);
    vec2 grid = vec2(uvec2(cell % cells, cell / cells) + offsets[vertex % 6u]);
    vec2 patchXY = vec2(patchIndex % patches, patchIndex / patches);
    vec2 uv = (patchXY + grid / float(cells)) / float(patches);
    float h = textureLod(heightMap, uv, 0.0).r * pc.terrain.y + pc.terrain.z;
    vec4 position = vec4((uv.x - 0.5) * pc.terrain.x, h, (uv.y - 0.5) * pc.terrain.x, 1.0);
    gl_Position = pc.viewProjection * position;
#ifdef TERRAIN_WORLD_GRID_COLOR
    terrainUV = uv;
    worldPosition = position.xyz;
#endif
}
