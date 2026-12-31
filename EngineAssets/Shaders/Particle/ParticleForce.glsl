// Optional world-space force over the ballistic birth trajectory. Cache only
// completed fixed steps. Fractional display samples never feed the next frame.
#ifdef __cplusplus
using glm::vec3;
using glm::cross;
using glm::dot;
#endif
struct ParticleFlow
{
    vec3 offset;
    vec3 speed;
    float steps;
};
ParticleFlow AdvanceField(ParticleFlow flow,vec3 birth,vec3 velocity,float age,
                          vec4 centerRadius,vec4 axisDrag,vec4 strength)
{
    const float dt=1.f/30.f;
    float target=floor(min(age,strength.w)*30.f);
    if (flow.steps>target)
    {
        flow.steps=0.f;
        flow.offset=vec3(0.f);
        flow.speed=vec3(0.f);
    }
    // A cold page or a seek can replay at most 12 s. Resident slots usually
    // integrate zero or one step, regardless of total particle lifetime.
    for (;flow.steps<target;flow.steps+=1.f)
    {
        float t=flow.steps*dt;
        vec3 p=birth+velocity*t+flow.offset-vec3(centerRadius);
        float fade=max(0.f,1.f-dot(p,p)/(centerRadius.w*centerRadius.w));
        vec3 force=(strength.y*cross(vec3(axisDrag),p)-strength.x*p)/centerRadius.w;
        if (strength.z>0.f)
            force+=strength.z*vec3(sin(p.y+t*1.7f)-cos(p.z-t),
                                   sin(p.z-t*.8f)-cos(p.x+t),
                                   sin(p.x+t)-cos(p.y+t*1.2f))*.5f;
        flow.speed=(flow.speed+force*(fade*dt))/(1.f+axisDrag.w*dt);
        flow.offset+=flow.speed*dt;
    }
    return flow;
}
vec3 DisplayField(ParticleFlow flow,float age)
{
    return flow.offset+flow.speed*(age-flow.steps*(1.f/30.f));
}
