// 归一化光学厚度分布。以接收点为一个固定节点，求正交二次式的另外两根。
// 查询点上的未知权重各取一半；空列、单面片和两薄层单独处理，避免奇异求逆。
float SmokePrefix(vec4 m,float z)
{
    if (z<=-1.0f) return 0.0f;
    if (z>=1.0f) return 1.0f;
    float variance=m.y-m.x*m.x;
    if (variance<1.e-7f) return smoothstep(m.x-.00025f,m.x+.00025f,z);
    float alpha=(m.z-2.0f*m.x*m.y+m.x*m.x*m.x)/variance;
    float halfSum=.5f*(m.x+alpha);
    float radical=sqrt(max(halfSum*halfSum-m.x*alpha+variance,0.0f));
    float first=halfSum-radical, second=halfSum+radical;
    float w=clamp((second-m.x)/max(2.0f*radical,1.e-6f),0.0f,1.0f);
    float pair=mix(smoothstep(second-.00025f,second+.00025f,z),
                   smoothstep(first-.00025f,first+.00025f,z),w);
    float residual=m.w-m.y*m.y-(m.z-m.y*m.x)*(m.z-m.y*m.x)/variance;
    // Fourth moments shrink with the fourth power of depth span. An absolute
    // epsilon incorrectly collapses continuous plumes to two opaque sheets.
    // Estimate the loss of precision at this depth from the raw fourth moment.
    float noise=max(abs(m.w)*1.0e-6f,1.e-17f);
    if (residual<=noise) return pair;
    vec4 d=m-z*vec4(1.0f,m.x,m.y,m.z);
    float det=d.x*d.z-d.y*d.y;
    if (abs(det)<1.e-14f) return pair;
    float p=(d.y*d.z-d.x*d.w)/det;
    float q=(d.y*d.w-d.z*d.z)/det;
    float disc=p*p-4.0f*q;
    if (!(disc>0.0f)) return pair;
    // 稳定求根，避开大根减法的精度损失。
    float a=-.5f*(p+(p<0.0f ? -1.0f : 1.0f)*sqrt(disc));
    if (abs(a)<1.e-10f) return pair;
    float b=q/a;
    vec2 denom=vec2((a-b)*(a-z),(b-a)*(b-z));
    if (min(abs(denom.x),abs(denom.y))<1.e-10f) return pair;
    vec2 weights=(d.y-d.x*vec2(b,a))/denom;
    float atQuery=1.0f-weights.x-weights.y;
    if (!(min(min(weights.x,weights.y),atQuery)>=-.001f)) return pair;
    float estimate=clamp(dot(weights,step(vec2(a,b),vec2(z)))+.5f*atQuery,0.0f,1.0f);
    return mix(pair,estimate,smoothstep(noise,4.0f*noise,residual));
}
