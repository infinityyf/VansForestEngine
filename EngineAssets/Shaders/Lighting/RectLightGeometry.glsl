#ifndef VANS_RECT_LIGHT_GEOMETRY_GLSL
#define VANS_RECT_LIGHT_GEOMETRY_GLSL
#include "../Lights/RectLightData.glsl"

// 归一化球面边积分；单位矩阵时闭合边界给出 J=E/pi。
// atan(sin,cos) 在接近反平行的边上仍保持正确极限，避免 acos/钝化分母丢能。
vec3 RectLightIntegrateEdgeVector(vec3 a, vec3 b)
{
    vec3 edge = cross(a, b);
    float sine = length(edge);
    if (sine <= 1e-20) return vec3(0.0);
    return (edge / sine) * (atan(sine, clamp(dot(a, b), -1.0, 1.0)) * 0.15915494309189535);
}

// 原矩形经过接收半球和 LTC 半球两次凸裁剪后最多六点，八槽覆盖整个过程。
int RectLightClipPolygon(vec3 vertices[8], int count, out vec3 result[8])
{
    int size = 0;
    if (count == 0) return size;
    vec3 previous = vertices[count - 1];
    for (int i = 0; i < count; ++i)
    {
        vec3 current = vertices[i];
        bool oldInside = previous.z >= 0.0;
        bool newInside = current.z >= 0.0;
        if (oldInside != newInside)
        {
            vec3 intersection = previous + previous.z / (previous.z - current.z) * (current - previous);
            intersection.z = 0.0;
            result[size++] = intersection;
        }
        if (newInside) result[size++] = current;
        previous = current;
    }
    return size;
}

mat3 RectLightSurfaceFrame(vec3 N, vec3 V)
{
    vec3 tangent = V - N * dot(V, N);
    float tangentSquared = dot(tangent, tangent);
    if (tangentSquared > 1e-8)
        tangent *= inversesqrt(tangentSquared);
    else
    {
        vec3 axis = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        tangent = normalize(cross(axis, N));
    }
    return transpose(mat3(tangent, cross(N, tangent), N));
}

// 输入必须已经裁到正半球。绕序只由发光面决定，不对负半球积分取绝对值。
float RectLightIntegrateClippedPolygon(vec3 vertices[8], int count)
{
    if (count < 3) return 0.0;
    for (int i = 0; i < count; ++i)
    {
        float lengthSquared = dot(vertices[i], vertices[i]);
        if (lengthSquared <= 1e-20) return 0.0;
        vertices[i] *= inversesqrt(lengthSquared);
    }
    vec3 integral = vec3(0.0);
    for (int i = 0; i < count; ++i)
        integral += RectLightIntegrateEdgeVector(vertices[i], vertices[(i + 1) % count]);
    return clamp(-integral.z, 0.0, 1.0);
}

// Exact four-edge integral when no horizon clipping is needed. Keeping the four
// vectors explicit avoids dynamically indexed polygon storage in the common case.
float RectLightIntegrateQuad(vec3 a, vec3 b, vec3 c, vec3 d, vec3 receiverNormal)
{
    vec4 squaredLengths = vec4(dot(a,a), dot(b,b), dot(c,c), dot(d,d));
    if (min(min(squaredLengths.x, squaredLengths.y), min(squaredLengths.z, squaredLengths.w)) <= 1e-20)
        return 0.0;
    vec4 inverseLengths = inversesqrt(squaredLengths);
    a *= inverseLengths.x; b *= inverseLengths.y;
    c *= inverseLengths.z; d *= inverseLengths.w;
    vec3 integral = RectLightIntegrateEdgeVector(a,b) + RectLightIntegrateEdgeVector(b,c) +
        RectLightIntegrateEdgeVector(c,d) + RectLightIntegrateEdgeVector(d,a);
    return clamp(-dot(integral,receiverNormal), 0.0, 1.0);
}

float LTC_EvaluateRect(mat3 inverseLTC, vec3 N, vec3 V, vec3 P,
    vec3 p0, vec3 p1, vec3 p2, vec3 p3, bool reverseWinding)
{
    mat3 frame = RectLightSurfaceFrame(N, V);
    vec3 a = frame * (p0 - P);
    vec3 b = frame * ((reverseWinding ? p3 : p1) - P);
    vec3 c = frame * (p2 - P);
    vec3 d = frame * ((reverseWinding ? p1 : p3) - P);
    vec3 ta = inverseLTC * a, tb = inverseLTC * b;
    vec3 tc = inverseLTC * c, td = inverseLTC * d;
    if (min(min(a.z,b.z),min(c.z,d.z)) >= 0.0 &&
        min(min(ta.z,tb.z),min(tc.z,td.z)) >= 0.0)
        return RectLightIntegrateQuad(ta,tb,tc,td,vec3(0,0,1));
    vec3 vertices[8], clipped[8];
    vertices[0] = a; vertices[1] = b; vertices[2] = c; vertices[3] = d;
    // 先保留真实接收面上方，再裁变换后的余弦域，镜面不得从真实背面获得能量。
    int count = RectLightClipPolygon(vertices, 4, clipped);
    for (int i = 0; i < count; ++i) vertices[i] = inverseLTC * clipped[i];
    count = RectLightClipPolygon(vertices, count, clipped);
    return RectLightIntegrateClippedPolygon(clipped, count);
}

// 面积积分已经包含平方反比；这里只应用有限影响范围窗口。
float RectLightRangeWindow(float distanceSquared, float range)
{
    if (range <= 0.0) return 0.0;
    float ratioSquared = distanceSquared / (range * range);
    float window = clamp(1.0 - ratioSquared * ratioSquared, 0.0, 1.0);
    return window * window;
}

float RectLightDiffuseGeometry(RectLightData light, vec3 normalWS, vec3 positionWS)
{
    vec3 delta = light.position_halfW.xyz - positionWS;
    float facing = dot(light.normal_halfH.xyz, -delta);
    bool twoSided = light.color_twoSided.w > 0.5;
    if ((!twoSided && facing <= 0.0) || facing == 0.0 ||
        light.position_halfW.w <= 0.0 || light.normal_halfH.w <= 0.0) return 0.0;
    vec3 right = light.right_range.xyz * light.position_halfW.w;
    vec3 up = light.up_intensity.xyz * light.normal_halfH.w;
    vec3 a = delta - right - up;
    vec3 b = facing < 0.0 ? delta - right + up : delta + right - up;
    vec3 c = delta + right + up;
    vec3 d = facing < 0.0 ? delta + right - up : delta - right + up;
    vec4 heights = vec4(dot(normalWS,a),dot(normalWS,b),dot(normalWS,c),dot(normalWS,d));
    if (min(min(heights.x,heights.y),min(heights.z,heights.w)) >= 0.0)
        return RectLightIntegrateQuad(a,b,c,d,normalWS);
    mat3 frame = RectLightSurfaceFrame(normalWS, normalWS);
    vec3 vertices[8], clipped[8];
    vertices[0] = frame * a; vertices[1] = frame * b;
    vertices[2] = frame * c; vertices[3] = frame * d;
    int count = RectLightClipPolygon(vertices, 4, clipped);
    return RectLightIntegrateClippedPolygon(clipped, count);
}

#endif
