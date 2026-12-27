#version 450
#extension GL_GOOGLE_include_directive : require
#include "../Common/CameraData.glsl"

layout(location = 0) out vec4 vCurrentClipPos;
layout(location = 1) out vec4 vPreviousClipPos;

void main()
{
	vec2 positions[3] = vec2[](
		vec2(-1.0, -1.0),
		vec2( 3.0, -1.0),
		vec2(-1.0,  3.0));
	vec2 ndc = positions[gl_VertexIndex];
	vec4 view = InverseProjectionMatrix * vec4(ndc, 1.0, 1.0);
	// 保留齐次射线的线性插值，片元阶段才除以各自的 clip.w。方向不带相机平移。
	vec4 directionWS = vec4(mat3(InverseViewMatrix) * view.xyz, 0.0);

	gl_Position = vec4(ndc, 1.0, 1.0);
	vCurrentClipPos = UnjitteredVPMatrix * directionWS;
	vPreviousClipPos = LastUnjitteredVPMatrix * directionWS;
}
