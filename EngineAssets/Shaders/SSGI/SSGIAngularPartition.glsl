#ifndef SSGI_ANGULAR_PARTITION_GLSL
#define SSGI_ANGULAR_PARTITION_GLSL
const uint SSGI_PARTITION_COUNT=31u,SSGI_PARTITION_CAPACITY=32u;
const uint SSGI_PARTITION_INVALID=0xffffffffu;
const float SSGI_PARTITION_PI=3.14159265358979323846;

float SSGI_DiffuseGuideBRDF(float cosine)
{
    // Three-band clamped cosine, evaluated by the SH addition theorem.
    return 0.09375+0.5*cosine+0.46875*cosine*cosine;
}

float SSGI_LumenImportanceScore(float brdf,float normalizedLighting)
{
    const float minimumPDF=0.1;
    float score=brdf*normalizedLighting;
    return brdf>=minimumPDF?max(score,minimumPDF):score;
}

uint SSGI_PartitionHash(uint value)
{value^=value>>16u;value*=0x7feb352du;value^=value>>15u;value*=0x846ca68bu;return value^(value>>16u);}

// φ 与 y=cosθ 构成等面积方向域。所有叶覆盖完整球面，五次四分恰好产生 31 叶。
uint SSGI_BuildAngularPartition(float inputScores[16],out uint leaves[32])
{
    uint refinedRoots=0u;
    for(uint refinement=0u;refinement<5u;++refinement)
    {
        uint selected=0u;float best=-1.0;
        for(uint root=0u;root<16u;++root)
        {
            float score=inputScores[root];
            score=isnan(score)||isinf(score)?1e-20:max(score,1e-20);
            if((refinedRoots&(1u<<root))==0u && score>best){best=score;selected=root;}
        }
        refinedRoots|=1u<<selected;
    }
    uint count=0u;
    for(uint root=0u;root<16u;++root)
    {
        if((refinedRoots&(1u<<root))==0u)leaves[count++]=root;
        else for(uint child=0u;child<4u;++child)
        {
            uvec2 cell=uvec2(root%4u,root/4u)*2u+uvec2(child&1u,child>>1u);
            leaves[count++]=16u+cell.y*8u+cell.x;
        }
    }
    leaves[31]=SSGI_PARTITION_INVALID;
    return refinedRoots;
}

uint SSGI_PartitionPack(uint leaf,vec2 jitter)
{
    uvec2 quantized=uvec2(clamp(floor(fract(jitter)*1024.0),vec2(0),vec2(1023)));
    return leaf|(quantized.x<<7u)|(quantized.y<<17u);
}
uint SSGI_PartitionLeaf(uint packed) {return packed&127u;}
vec2 SSGI_PartitionJitter(uint frame,uint anchor,uint leaf)
{
    uint seed=SSGI_PartitionHash(anchor^SSGI_PartitionHash(leaf+0x9e3779b9u));
    vec2 offset=vec2(seed&65535u,seed>>16u)/65536.0;
    return fract(offset+float(frame&65535u)*vec2(0.7548776662466927,0.5698402909980532));
}
vec4 SSGI_PartitionDirectionMeasure(uint packed)
{
    uint leaf=SSGI_PartitionLeaf(packed),resolution=leaf<16u?4u:8u,index=leaf<16u?leaf:leaf-16u;
    vec2 jitter=(vec2((packed>>7u)&1023u,(packed>>17u)&1023u)+0.5)/1024.0;
    vec2 uv=(vec2(index%resolution,index/resolution)+jitter)/float(resolution);
    float y=2.0*uv.y-1.0,phi=2.0*SSGI_PARTITION_PI*uv.x,r=sqrt(max(0.0,1.0-y*y));
    return vec4(r*cos(phi),y,r*sin(phi),4.0*SSGI_PARTITION_PI/float(resolution*resolution));
}
vec3 SSGI_PartitionCanonicalDirection(uint fineCell)
{
    vec2 uv=(vec2(fineCell%8u,fineCell/8u)+0.5)/8.0;
    float y=2.0*uv.y-1.0,phi=2.0*SSGI_PARTITION_PI*uv.x,r=sqrt(max(0.0,1.0-y*y));
    return vec3(r*cos(phi),y,r*sin(phi));
}
uint SSGI_PartitionFineCell(uint leaf,uint child)
{
    if(leaf>=16u)return leaf-16u;
    uvec2 cell=uvec2(leaf%4u,leaf/4u)*2u+uvec2(child&1u,child>>1u);
    return cell.y*8u+cell.x;
}
#endif
