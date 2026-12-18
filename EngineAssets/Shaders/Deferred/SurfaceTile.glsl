#include "SurfaceTiles.h"
#include "../Common/CameraData.glsl"
layout(location = 0) in vec3 inPosition;
layout(set = 1, binding = 40, std430) readonly buffer SurfaceTiles { uint tiles[]; };

void main()
{
    uvec2 grid = (uvec2(ScreenParams.xy) + SURFACE_MASK_SIZE - 1u) / SURFACE_MASK_SIZE;
    uint width = (grid.x + 1u) / 2u;
    uint index = gl_InstanceIndex;
    uvec2 cell = 2u * uvec2(index % width, index / width);
    // Repeat the edge mask for partial quads. The viewport clips the padded pixels.
    uvec2 last = min(cell + 1u, grid - 1u);
    uint row = cell.y * grid.x, nextRow = last.y * grid.x;
    uint mask = tiles[row + cell.x] | tiles[row + last.x] | tiles[nextRow + cell.x] | tiles[nextRow + last.x];
    if ((mask & SURFACE_BIT) == 0u)
    {
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        return;
    }
    vec2 corner = inPosition.xy * vec2(0.5, -0.5) + 0.5;
    vec2 uv = (vec2(cell) * SURFACE_MASK_SIZE + corner * SURFACE_DRAW_SIZE) / ScreenParams.xy;
    gl_Position = vec4(uv * vec2(2.0, -2.0) + vec2(-1.0, 1.0), inPosition.z, 1.0);
}
