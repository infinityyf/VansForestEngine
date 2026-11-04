#version 450
#extension GL_GOOGLE_include_directive : require
#include "../Common/ModelData.glsl"
#include "../Common/VansDrawSubmission.glsl"
layout(std140,set=1,binding=0) uniform WorldShadowView {
    mat4 viewProjection;vec4 lightDirection;vec4 sampling;uvec4 state;
} worldShadow;
layout(location=0) in vec4 position;
void main() {
    VansDrawData data=VansGetDrawData();
    gl_Position=worldShadow.viewProjection*ModelBuffer.transforms[data.transformIndex].ModelMatrix*position;
}
