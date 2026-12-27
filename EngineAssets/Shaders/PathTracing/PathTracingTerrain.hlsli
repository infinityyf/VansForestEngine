#include "PathTracingWeather.hlsli"
#include "PathTracingInteraction.hlsli"
[[vk::binding(19, 0)]] StructuredBuffer<float> terrainHeights;

// Cells are between texel centres. The two half-cells at either end extend the
// border height to the exact world edge, like the terrain's clamp sampler.
float4 PTTerrainCell(int2 cell)
{
    uint2 lo = uint2(max(cell - 1, 0)), hi = min(uint2(cell), frame.terrain.xy - 1u);
    uint2 row = uint2(lo.y, hi.y) * frame.terrain.x;
    float a = terrainHeights[row.x + lo.x], b = terrainHeights[row.x + hi.x];
    float c = terrainHeights[row.y + lo.x], d = terrainHeights[row.y + hi.x];
    return float4(a, b-a, c-a, (d-c)-(b-a));
}
float3 PTTerrainPolynomial(float4 h, float2 p, float2 d)
{
    return float3(h.x + dot(h.yz,p) + h.w*p.x*p.y, dot(h.yz+h.w*p.yx,d), h.w*d.x*d.y);
}
float PTTerrainRoot(float3 height, float y, float dy, float lengthT)
{
    // Along a ray the bilinear patch becomes a quadratic. Work relative to
    // this cell's entry point to avoid cancellation on distant, grazing rays.
    float c = y - height.x, b = dy - height.y, a = -height.z;
    if (a == 0.0)
    {
        float r = b != 0.0 ? -c/b : -1.0;
        return r <= lengthT ? r : -1.0;
    }
    float disc = b*b - 4.0*a*c;
    if (disc < 0.0) return -1.0;
    float q = -0.5 * (b + (b >= 0.0 ? sqrt(disc) : -sqrt(disc)));
    float2 r = q != 0.0 ? float2(q/a, c/q) : float2(0,0);
    float root = min(r.x,r.y);
    if (root < 0.0) root = max(r.x,r.y);
    return root <= lengthT ? root : -1.0;
}
bool PTTerrainClip(float2 o, float2 d, float2 low, float2 high, inout float t, inout float limit)
{
    [unroll] for (uint k = 0; k < 2; ++k)
    {
        if (d[k] == 0.0)
        {
            if (o[k] < low[k] || o[k] > high[k]) return false;
            continue;
        }
        float a = (low[k]-o[k])/d[k], b = (high[k]-o[k])/d[k];
        t = max(t,min(a,b)); limit = min(limit,max(a,b));
    }
    return t <= limit;
}
float2 PTTerrainExit(float2 origin,float2 d,int2 cell,int2 stepCell)
{
    float2 edge = float2(cell + max(stepCell,0)) - origin;
    return float2(d.x != 0 ? edge.x/d.x : 1e30, d.y != 0 ? edge.y/d.y : 1e30);
}
float PTTerrainIntersect(uint tile, float3 origin, float3 direction, float limit)
{
    int2 first = int2(tile % frame.terrain.z, tile / frame.terrain.z) * 8;
    int2 last = min(first + 7, int2(frame.terrain.xy));
    float2 o = (origin.xz / frame.ground.x + 0.5) * frame.terrain.xy + 0.5;
    float2 d = direction.xz * (float2(frame.terrain.xy) / frame.ground.x);
    float2 low = max(float2(first),0.5), high = min(float2(last+1), float2(frame.terrain.xy)+0.5);
    float t = 0.0;
    if (!PTTerrainClip(o,d,low,high,t,limit)) return -1.0;
    float enter = limit, leave = limit;
    float2 size = 0.0, localOrigin = 0.0, localDir = 0.0;
    int2 localCell = 0;
    int steps = 15;
    if (terrainInteraction.channels.z != 0u)
    {
        float4 rect = terrainInteraction.worldRect;
        enter = t;
        if (PTTerrainClip(origin.xz,direction.xz,rect.xy,rect.xy+rect.zw,enter,leave) && enter < leave)
        {
            size = PTInteractionSize();
            localOrigin = (origin.xz-rect.xy)*(size/rect.zw)+0.5;
            localDir = direction.xz*(size/rect.zw);
            localCell = int2(clamp(localOrigin+enter*localDir,0.0,size));
            steps += 2 + int(size.x+size.y);
        }
        else enter = leave = limit;
    }
    int2 cell = clamp(int2(floor(o+t*d)),first,last);
    int2 stepCell = int2(sign(d));
    // Split at a boundary of either grid. Both bilinear heights are quadratic along the ray.
    [loop] for (int i=0; i<steps && t<=limit && all(cell>=first) && all(cell<=last); ++i)
    {
        float2 exitT = PTTerrainExit(o,d,cell,stepCell);
        float next = min(t < enter ? enter : limit,min(exitT.x,exitT.y));
        float3 height = PTTerrainPolynomial(PTTerrainCell(cell),saturate(o+t*d-float2(cell)),d);
        if (t>=enter && t<leave)
        {
            float2 lo,span;
            float4 patch = PTInteractionCell(localCell,size,lo,span);
            height += PTTerrainPolynomial(patch,saturate((localOrigin+t*localDir-lo)/span),localDir/span);
            float2 edge = PTTerrainExit(localOrigin,localDir,localCell,stepCell);
            next = min(next,min(leave,min(edge.x,edge.y)));
            if (edge.x <= next) localCell.x += stepCell.x;
            if (edge.y <= next) localCell.y += stepCell.y;
        }
        float root = PTTerrainRoot(height, origin.y+t*direction.y, direction.y, next-t);
        if (root >= 0.0) return t+root;
        if (next >= limit) break;
        if (exitT.x <= next) cell.x += stepCell.x;
        if (exitT.y <= next) cell.y += stepCell.y;
        t = max(t,next);
    }
    return -1.0;
}
void PTTerrainHit(inout PTHit hit, float3 direction)
{
    hit.uv = saturate(hit.position.xz / frame.ground.x + 0.5);
    float2 p = hit.uv * frame.terrain.xy + 0.5;
    float4 h = PTTerrainCell(int2(p));
    float2 slope = (h.yz + h.w * frac(p.yx)) * (float2(frame.terrain.xy) / frame.ground.x);
    if (terrainInteraction.channels.z != 0u)
    {
        float4 rect = terrainInteraction.worldRect;
        float2 uv = (hit.position.xz-rect.xy)/rect.zw;
        if (all(uv>=0.0) && all(uv<1.0))
        {
            float2 size = PTInteractionSize(), lo,span;
            float2 q = uv*size+0.5;
            float4 patch = PTInteractionCell(int2(q),size,lo,span);
            slope += (patch.yz+patch.w*((q-lo)/span).yx)*(size/rect.zw)/span;
        }
    }
    float3 n = normalize(float3(-slope.x,1,-slope.y));
    hit.entering = dot(n,direction) < 0.0;
    hit.geometricNormal = hit.normal = hit.entering ? n : -n;
}
PTMaterial PTTerrainMaterial(inout PTHit hit, float3 direction, uint base)
{
    PTMaterial m = (PTMaterial)0;
    float4 a = PTTexture(base,hit.uv), b = PTTexture(base+1u,hit.uv);
    float sum = 0.0;
    for (uint j=0; j<frame.terrain.w; ++j) sum += j < 4 ? a[j&3u] : b[j&3u];
    if (sum <= 0.001) { a.x = 1.0; sum = 1.0; }
    float3 tangentNormal = 0.0;
    float total = 0.0;
    for (uint i=0; i<frame.terrain.w; ++i)
    {
        float w = (i < 4 ? a[i&3u] : b[i&3u]) / sum;
        if (w <= 0.001) continue;
        uint layer = base+2u+i*3u;
        float2 uv = hit.uv * frame.tiling[i>>2u][i&3u];
        float4 mask = PTTexture(layer+2u,uv);
        if (w < 0.999)
        {
            uint t = layer+2u;
            float center = textures[NonUniformResourceIndex(t)].SampleLevel(
                samplers[NonUniformResourceIndex(t)],float2(0.5,0.5),32.0).b;
            w *= exp2(2.0 * clamp((mask.b-center)/max(center,1.0-center),-1.0,1.0));
        }
        total += w;
        m.baseColor += PTTexture(layer,uv).rgb * w;
        m.roughness += (1.0-mask.a) * w;
        m.terrainAO += mask.g * w;
        tangentNormal += VansDecodeTangentNormal(PTTexture(layer+1u,uv).rgb) * w;
    }
    m.baseColor /= total;
    m.roughness = saturate(m.roughness / total);
    m.terrainAO = max(frame.ground.y, saturate(m.terrainAO / total));
    m.specular = 0.5;
    float3 n = hit.entering ? hit.geometricNormal : -hit.geometricNormal;
    TerrainApplyInteraction(hit.position.xz,m.baseColor,n);
    float3 t = float3(1,0,0)-n*n.x, z = float3(0,0,1)-n*n.z;
    float scale = rsqrt(max(dot(t,t),dot(z,z)));
    PTTangentFrame basis = { t*scale, z*scale, n };
    float3 normal = basis * tangentNormal;
    if (dot(normal,normal) < 1e-8) normal = n;
    if (frame.ground.z > 0.0)
    {
        float water;
        uint flags = SurfaceWeatherWetFilmBit | SurfaceWeatherPuddleBit | (frame.ground.w > 0.0 ? SurfaceWeatherRippleBit : 0u);
        SurfaceWeatherApplyGround(m.baseColor,m.roughness,normal,n,basis,hit.position.xz,flags,water);
        m.specular = lerp(m.specular,surfaceWeatherFrame.groundResponse.w / 0.08,water);
    }
    if (!hit.entering) normal = -normal;
    if (dot(normal,direction) < -1e-5 && dot(normal,hit.geometricNormal) > 0.0) hit.normal = normalize(normal);
    return m;
}
