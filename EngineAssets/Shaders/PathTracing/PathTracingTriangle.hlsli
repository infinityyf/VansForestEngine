// Shared tail of a committed triangle and a verified camera hit. Return to the calling trace.
#ifdef PT_WITH_REGIR
    float2 uv0 = PTAttribute(mesh,tri.x,1).xy, uv1 = PTAttribute(mesh,tri.y,1).xy, uv2 = PTAttribute(mesh,tri.z,1).xy;
    hit.uv = uv0*(1.0-hit.bary.x-hit.bary.y) + uv1*hit.bary.x + uv2*hit.bary.y;
#else
    hit.uv = PTInterpolate(mesh, tri, hit.bary, 1).xy;
#endif
    float3 winding;
    hit.area = PTTriangleArea(areaNormal, winding);
    hit.geometricNormal = hit.area > 0.0 ? winding : -direction;
    hit.entering = dot(hit.geometricNormal, direction) < 0.0;
    if (dot(hit.geometricNormal, direction) > 0.0) hit.geometricNormal = -hit.geometricNormal;
    hit.normal = hit.geometricNormal;
#ifdef PT_WITH_REGIR
    if (terminal) return true;
    // Skin albedo also remodulates RELAX. A level-zero fetch here aliases
    // pores back into the reconstructed signal even after perfect denoising.
    const uint special = PT_GLASS|PT_UNLIT|PT_CLOTH|PT_TREE|PT_LEAF|PT_HAIR|PT_GRASS|PT_SUBSURFACE;
    bool gradients = !(data.geometry.z & special);
    PTHit footprint = hit;
#ifdef PT_QUERY_HIT
    // A straight path through a sheet still has the camera's ray cone.
    // Its width depends on the full distance, not just the last segment.
    if (primary && splitPane && (data.geometry.z & PT_GLASS)) gradients = true;
    if (primary && any(origin!=frame.camera.xyz)) footprint.distance = distance(frame.camera.xyz,hit.position);
#endif
    if (primary && gradients && hit.area>1e-10)
        hit.uvGrad = PTPrimaryGrad(footprint,direction,ab,ac,uv1-uv0,uv2-uv0);
#endif
    // Mirrored instances reverse winding. For glass without a vertex normal
    // recover the outward side before choosing the incident medium.
    if ((data.geometry.z & PT_GLASS) && meshes[mesh].offsets.w == ~0u && hit.area > 0.0)
    {
        float3 outward = determinant(PT_WORLD_TO_OBJECT) < 0.0 ? -winding : winding;
        hit.entering = dot(outward, direction) < 0.0;
    }
    if (!(data.geometry.z & PT_UNLIT) && meshes[mesh].offsets.w != ~0u)
    {
        float3 n = PTInterpolate(mesh, tri, hit.bary, 2).xyz;
        float3x3 inverseModel = PT_WORLD_TO_OBJECT;
        float3 world = mul(n, inverseModel);
        float n2 = dot(world,world);
        // Infer medium transitions from the outward normal before face forwarding.
        if (n2 > 0.0 && isfinite(n2)) world *= rsqrt(n2);
        else world = hit.area > 0.0 ? (determinant(inverseModel) < 0.0 ? -winding : winding) : -direction;
        hit.entering = dot(world, direction) < 0.0;
        if (data.geometry.z & (PT_NORMAL | PT_CLOTH | PT_HAIR))
        {
            float4 t;
            if (data.geometry.z & PT_GRASS)
            {
#ifdef PT_WITH_REGIR
                float2 du = uv1 - uv0, dv = uv2 - uv0;
#else
                float2 uv = PTAttribute(mesh, tri.x, 1).xy;
                float2 du = PTAttribute(mesh, tri.y, 1).xy - uv, dv = PTAttribute(mesh, tri.z, 1).xy - uv;
#endif
                float orientation = sign(du.x * dv.y - du.y * dv.x);
                t.xyz = (ab * dv.y - ac * du.y) * orientation;
                t.w = sign(dot(cross(world, t.xyz), (ac * du.x - ab * dv.x) * orientation));
            }
            else t = PTInterpolate(mesh, tri, hit.bary, 3);
            float3 tangent = mul((float3x3)data.objectToWorld, t.xyz);
            tangent -= world * dot(tangent, world);
            float3 bitangent;
            if (dot(tangent, tangent) < 1e-8) PTBasis(world, tangent, bitangent);
            else tangent = normalize(tangent);
            if ((data.geometry.z & PT_CLOTH) && !hit.entering) world = -world;
            bitangent = cross(world, tangent) * ((t.w < 0.0) != (determinant(inverseModel) < 0.0) ? -1.0 : 1.0);
            if (data.geometry.z & PT_NORMAL)
            {
                float3 map = VansDecodeTangentNormal(PTSurfaceTexture(PTTextureBase(data) + 1u, hit).rgb);
                if (data.geometry.z & PT_GLASS) map.xy *= customMaterials[data.geometry.y].values[3].x;
                if (data.geometry.z & PT_GRASS) map.xy *= f16tof32(data.geometry.y);
                if (data.geometry.z & PT_SKIN) map.xy *= clamp(skinMaterials[data.geometry.y & 0xffffu].surface.y, 0.0, 2.0);
                if (data.geometry.z & PT_HAIR) map.xy *= hairMaterials[data.geometry.y].scattering.w;
                world = normalize(tangent * map.x + bitangent * map.y + world * map.z);
            }
            if (data.geometry.z & PT_HAIR)
            {
                float strength = hairMaterials[data.geometry.y].coverage.z;
                if (strength > 0.0)
                {
                    float2 flow = PTTexture(PTTextureBase(data)+5u,hit.uv).rg*2.0-1.0;
                    if (dot(flow,flow)>1e-10)
                        tangent = lerp(tangent,normalize(tangent*flow.x+bitangent*flow.y),strength);
                }
                tangent -= world*dot(tangent,world);
                if (dot(tangent,tangent)<1e-10) PTBasis(world,tangent,bitangent);
                hit.fiber = normalize(tangent);
            }
#ifdef PT_WITH_CLOTH
            if (data.geometry.z & PT_CLOTH)
            {
                ClothMaterialPayload c = clothMaterials[data.geometry.y];
                float angle = c.surface.z;
                if (c.flags.z)
                {
                    float2 axis = PTTexture(PTTextureBase(data) + 5u, hit.uv).rg * 2.0 - 1.0;
                    if (dot(axis, axis) > 1e-4) angle += 0.5 * atan2(axis.y, axis.x);
                }
                hit.fiber = cos(angle) * tangent + sin(angle) * bitangent;
            }
#endif
        }
        if (dot(world, hit.geometricNormal) < 0.0) world = -world;
        if (dot(world, direction) < -1e-5) hit.normal = world;
    }
    return true;
