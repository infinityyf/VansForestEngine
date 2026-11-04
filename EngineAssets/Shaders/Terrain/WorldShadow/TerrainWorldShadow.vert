#version 450
layout(set=1,binding=0) uniform sampler2D heightMap;
layout(push_constant) uniform TerrainWorldShadowPC {mat4 viewProjection;vec4 terrain;} pc;
void main() {
    const uvec2 offsets[6]=uvec2[](uvec2(0,0),uvec2(0,1),uvec2(1,0),uvec2(1,0),uvec2(0,1),uvec2(1,1));
    uint cell=uint(gl_VertexIndex)/6u,patchIndex=uint(gl_InstanceIndex);
    vec2 grid=vec2(uvec2(cell%64u,cell/64u)+offsets[uint(gl_VertexIndex)%6u]);
    vec2 patchXY=vec2(patchIndex%16u,patchIndex/16u);
    vec2 uv=(patchXY+grid/64.)/16.;
    float h=textureLod(heightMap,uv,0).r*pc.terrain.y+pc.terrain.z;
    gl_Position=pc.viewProjection*vec4((uv.x-.5)*pc.terrain.x,h,(uv.y-.5)*pc.terrain.x,1);
}
