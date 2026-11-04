#version 450
#extension GL_EXT_nonuniform_qualifier : require
layout(set=0,binding=50) uniform sampler2D globalPBRTextures[];
layout(push_constant) uniform TreeWorldShadowPC {vec4 anchorRadius;vec4 atlasLayout;ivec4 draw;} pc;
layout(location=0) in vec2 tileUV;
layout(location=1) flat in uint tileIndex;
void main() {
    vec2 grid=pc.atlasLayout.zw;
    int textureIndex=nonuniformEXT(pc.draw.x*5);
    vec2 pixels=vec2(textureSize(globalPBRTextures[textureIndex],0))/grid;
    vec2 dx=dFdx(tileUV)*pixels,dy=dFdy(tileUV)*pixels;
    float mip=clamp(.5*log2(max(max(dot(dx,dx),dot(dy,dy)),1.e-8)),0.,log2(min(pixels.x,pixels.y)/16.));
    vec2 margin=vec2(exp2(mip)*.5)/pixels;
    vec2 origin=vec2(tileIndex%uint(grid.x),tileIndex/uint(grid.x));
    if(textureLod(globalPBRTextures[textureIndex],(origin+clamp(tileUV,margin,1.-margin))/grid,mip).a<.5)discard;
}
