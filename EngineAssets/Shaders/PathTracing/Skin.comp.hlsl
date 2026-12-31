// Same packed position/UV/normal/(tangent, sign) stream used by VansMesh.
// Only deformation is private to PT. The raster pose and skin weights are borrowed.
struct PTVertexRange { uint count; uint stride; };
[[vk::push_constant]] PTVertexRange range;
[[vk::binding(0, 0)]] StructuredBuffer<uint16_t> source;
[[vk::binding(1, 0)]] StructuredBuffer<int4> bones;
[[vk::binding(2, 0)]] StructuredBuffer<float4> weights;
[[vk::binding(3, 0)]] StructuredBuffer<float4x4> pose;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint16_t> output;

float3 Unpack(uint index)
{
    return f16tof32(uint3(source[index], source[index + 1], source[index + 2]));
}
void Pack(uint index, float3 v)
{
    uint3 packed = f32tof16(v);
    output[index] = uint16_t(packed.x);
    output[index + 1] = uint16_t(packed.y);
    output[index + 2] = uint16_t(packed.z);
}
float3 Deform(float3x3 skin, float3 v)
{
    float3 value = mul(skin, v);
    return dot(value, value) > 1e-8 ? normalize(value) : v;
}
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= range.count) return;
    uint base = id.x * range.stride;
    float4x4 skin = (float4x4)0;
    uint row = id.x;
    [unroll] for (uint group = 0; group < 2; ++group)
    {
        float4 w = weights[row];
        int4 indices = bones[row];
        uint offset = asuint(indices.x) >> 8;
        indices.x &= 255;
        [unroll] for (uint i = 0; i < 4; ++i)
            if (w[i] != 0.0) skin += pose[indices[i]] * w[i];
        if (offset == 0) break;
        row += offset;
    }
    Pack(base, mul(skin, float4(Unpack(base), 1.0)).xyz);
    output[base + 3] = source[base + 3];
    output[base + 4] = source[base + 4];
    Pack(base + 5, Deform((float3x3)skin, Unpack(base + 5)));
    if (range.stride == 12)
    {
        Pack(base + 8, Deform((float3x3)skin, Unpack(base + 8)));
        output[base + 11] = source[base + 11];
    }
}
