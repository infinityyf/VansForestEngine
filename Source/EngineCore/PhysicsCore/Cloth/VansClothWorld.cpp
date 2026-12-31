#include "../VansPhysics.h"
#include "VansClothWorld.h"
#include "VansClothCollision.h"
#if FOREST_CLOTH_AVX2
#include "VansClothContactAvx2.h"
#endif
#include "VansClothContact.h"
#include "../../RuntimeCore/VansGenerationPool.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansFileFingerprint.h"
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace VansEngine
{
namespace
{
constexpr double MinimumContactForceFrequency=480.0;
constexpr std::uint32_t MaximumIntegrationSteps=512;
constexpr double MaximumRelativeTravelPerEdge=0.0625;
constexpr double MaximumForceShapeTravelPerEdge=0.25;
constexpr double ConstraintStrainTarget=0.03125;
constexpr double SimulationOriginRebaseDistance=1.0;
bool Finite(const glm::vec3& value)
{ return std::isfinite(value.x)&&std::isfinite(value.y)&&std::isfinite(value.z); }

glm::vec3 Scale(const glm::mat4& matrix)
{ return {glm::length(glm::vec3(matrix[0])),glm::length(glm::vec3(matrix[1])),glm::length(glm::vec3(matrix[2]))}; }

glm::quat Rotation(const glm::mat4& matrix)
{
    const auto scale=Scale(matrix);
    return glm::normalize(glm::quat_cast(glm::mat3(glm::vec3(matrix[0])/scale.x,
        glm::vec3(matrix[1])/scale.y,glm::vec3(matrix[2])/scale.z)));
}

glm::mat4 SampleRoot(const glm::mat4& a,const glm::mat4& b,float alpha)
{
    return glm::translate(glm::mat4(1),glm::mix(glm::vec3(a[3]),glm::vec3(b[3]),alpha))*
        glm::mat4_cast(glm::slerp(Rotation(a),Rotation(b),alpha))*glm::scale(glm::mat4(1),Scale(b));
}

struct KinematicSample
{
    glm::mat4 root{1};
    std::vector<glm::vec3> pins;
    std::vector<glm::vec4> spheres;
};

struct Instance
{
    std::shared_ptr<const VansClothPreparedMesh> mesh;
    std::shared_ptr<const VansClothTopology> topology;
    VansClothSettings settings;
    bool registered=false,initialized=false,everEnabled=false;
    VansClothFrameInput previousInput,currentInput;
    std::vector<glm::vec3> presentation,pending;
    Cloth::Points previousLocal,presentationStart;
    KinematicSample solved,sampled,integrationStart,integrationTarget;
    glm::dvec3 simulationOrigin{0};
    Cloth::Points position,velocity,predicted;
    std::vector<float> inverseMass;
    Cloth::MaterialState material;
    Cloth::Collision collision;
    struct Cell {glm::vec3 nearest,lower,upper;unsigned allowed;bool snap;};
    std::vector<Cell> rounding;
    std::vector<glm::vec3> aerodynamicForce,particleVelocity;
    std::vector<float> aerodynamicSlope;
    std::vector<glm::dvec3> predictedTravel;
    VansClothDiagnostics diagnostics;
    bool hasVelocityHistory=false;
    std::uint64_t lastWork=0;
};

float ContactThickness(const Instance& instance)
{
    // 渲染残差是正交旋转的凸组合，长度不超过静态包络；碰撞半径据此覆盖完整表现表面。
    return instance.settings.thickness+instance.mesh->surfaceEnvelope;
}

float SelfCollisionDistance(const Instance& instance)
{
    return instance.settings.selfCollisionDistance>0?
        instance.settings.selfCollisionDistance+2*instance.mesh->surfaceEnvelope:0;
}

void RebaseSimulationOrigin(Instance& i,glm::vec3 position)
{
    const auto shift=i.simulationOrigin-glm::dvec3(position);
    if(glm::dot(shift,shift)<SimulationOriginRebaseDistance*SimulationOriginRebaseDistance)return;
    for(std::uint32_t p=0;p<i.inverseMass.size();++p)
        i.position.Set(p,glm::vec3(glm::dvec3(i.position.Get(p))+shift));
    i.simulationOrigin=position;
}

void InterpolateKinematics(const glm::mat4& aRoot,const std::vector<glm::vec3>& aPins,const std::vector<glm::vec4>& aSpheres,
    const glm::mat4& bRoot,const std::vector<glm::vec3>& bPins,const std::vector<glm::vec4>& bSpheres,
    float alpha,KinematicSample& sample)
{
    // 端点直接使用已准入的姿态，避免分解/重组为同一 root 制造数值上的伪运动。
    if(alpha==0)
    {
        sample.root=aRoot;sample.pins=aPins;sample.spheres=aSpheres;return;
    }
    const bool sameRoot=aRoot==bRoot;
    if(alpha==1 || (sameRoot && aPins==bPins && aSpheres==bSpheres))
    {
        sample.root=bRoot;sample.pins=bPins;sample.spheres=bSpheres;return;
    }
    sample.pins.resize(bPins.size());sample.spheres.resize(bSpheres.size());
    if(sameRoot)
    {
        sample.root=bRoot;
        const auto position=[&](const glm::vec3& a,const glm::vec3& b)
        { return glm::vec3(glm::mix(glm::dvec3(a),glm::dvec3(b),double(alpha))); };
        for(std::size_t i=0;i<sample.pins.size();++i)sample.pins[i]=position(aPins[i],bPins[i]);
        for(std::size_t i=0;i<sample.spheres.size();++i)
            sample.spheres[i]={position(glm::vec3(aSpheres[i]),glm::vec3(bSpheres[i])),glm::mix(aSpheres[i].w,bSpheres[i].w,alpha)};
        return;
    }
    sample.root=SampleRoot(aRoot,bRoot,alpha);
    const auto inverseA=glm::inverse(glm::dmat4(aRoot)),inverseB=glm::inverse(glm::dmat4(bRoot));
    const auto root=glm::dmat4(sample.root);
    const auto position=[&](const glm::vec3& a,const glm::vec3& b)
    {
        const auto localA=inverseA*glm::dvec4(glm::dvec3(a),1),localB=inverseB*glm::dvec4(glm::dvec3(b),1);
        return glm::vec3(root*glm::mix(localA,localB,double(alpha)));
    };
    // Kinematics sharing a rigid follow frame must share its rotation arc.
    // Interpolating their world points along chords would deform the pin row
    // relative to the interpolated root, especially during a quick turn.
    for(std::size_t i=0;i<sample.pins.size();++i)sample.pins[i]=position(aPins[i],bPins[i]);
    for(std::size_t i=0;i<sample.spheres.size();++i)
        sample.spheres[i]={position(glm::vec3(aSpheres[i]),glm::vec3(bSpheres[i])),glm::mix(aSpheres[i].w,bSpheres[i].w,alpha)};
}

void SampleInput(Instance& instance,float alpha)
{
    const auto& a=instance.previousInput;const auto& b=instance.currentInput;
    InterpolateKinematics(a.rootWorld,a.pinnedWorld,a.spheresWorld,b.rootWorld,b.pinnedWorld,b.spheresWorld,alpha,instance.sampled);
}

struct WindVolume
{
    glm::vec3 minimum{0},inverseExtent{0},mean{0};
    std::array<glm::vec3,8> corners{};
    float variation=0;

    glm::vec3 At(const glm::vec3& position) const
    {
        const auto t=glm::clamp((position-minimum)*inverseExtent,glm::vec3(0),glm::vec3(1));
        return glm::mix(glm::mix(glm::mix(corners[0],corners[1],t.x),glm::mix(corners[2],corners[3],t.x),t.y),
            glm::mix(glm::mix(corners[4],corners[5],t.x),glm::mix(corners[6],corners[7],t.x),t.y),t.z);
    }
};

WindVolume SampleWindVolume(const Instance& instance,float alpha)
{
    WindVolume volume;
    const auto& a=instance.previousInput.wind;const auto& b=instance.currentInput.wind;
    const auto av=a.VelocityMetersPerSecond(),bv=b.VelocityMetersPerSecond();
    volume.mean=glm::mix(glm::vec3(av[0],av[1],av[2]),glm::vec3(bv[0],bv[1],bv[2]),alpha);
    if((a.turbulenceIntensity==0 || a.speedMetersPerSecond==0) &&
       (b.turbulenceIntensity==0 || b.speedMetersPerSecond==0))
    {volume.corners.fill(volume.mean);return volume;}
    glm::vec3 maximum(-(std::numeric_limits<float>::max)());
    volume.minimum=glm::vec3((std::numeric_limits<float>::max)());
    for(std::uint32_t p=0;p<instance.inverseMass.size();++p)
    {const auto v=instance.position.Get(p);volume.minimum=glm::min(volume.minimum,v);maximum=glm::max(maximum,v);}
    volume.inverseExtent=glm::vec3(1)/glm::max(maximum-volume.minimum,glm::vec3(1.e-4f));
    volume.mean=glm::vec3(0);
    for(unsigned corner=0;corner<volume.corners.size();++corner)
    {
        const auto local=glm::vec3((corner&1)?maximum.x:volume.minimum.x,
            (corner&2)?maximum.y:volume.minimum.y,(corner&4)?maximum.z:volume.minimum.z);
        const auto world=glm::vec3(glm::dvec3(local)+instance.simulationOrigin);
        const std::array<float,3> point{world.x,world.y,world.z};
        const auto va=a.VelocityAt(point,a.timeSeconds),vb=b.VelocityAt(point,b.timeSeconds);
        volume.corners[corner]=glm::mix(glm::vec3(va[0],va[1],va[2]),glm::vec3(vb[0],vb[1],vb[2]),alpha);
        volume.mean+=volume.corners[corner]/8.f;
    }
    for(const auto& v:volume.corners)volume.variation=std::max(volume.variation,glm::length(v-volume.mean));
    return volume;
}

// 代理衣物的材料内独立限伸，粒子接触检测覆盖完整线段。
// 带外形的衣物和未绑定的直接网格仍按最大运动量与材料残差细分。
bool SurfaceSolver(const Instance& s)
{
    return s.mesh->hasSurfaceSkinning && s.currentInput.spheresWorld.empty();
}

struct Budget {double samples,material;};
Budget RequiredWork(Instance& instance,float alpha,double h,WindVolume& wind)
{
    VANS_PROFILE_SCOPE("Cloth::IterationBudget",Vans::ProfileCategory::Physics);
    SampleInput(instance,alpha);
    RebaseSimulationOrigin(instance,glm::vec3(instance.sampled.root[3]));
    const bool moving=instance.sampled.root!=instance.solved.root;
    const auto motion=moving?glm::dmat4(instance.sampled.root)*glm::inverse(glm::dmat4(instance.solved.root)):glm::dmat4(1);
    const bool aerodynamics=instance.settings.dragCoefficient>0 || instance.settings.liftCoefficient>0;
    if(aerodynamics)wind=SampleWindVolume(instance,alpha);
    const auto air=glm::dvec3(wind.mean);
    instance.predictedTravel.resize(instance.inverseMass.size());
    const bool external=!instance.sampled.spheres.empty();
    double particleTravel2=0,shapeTravel=0,airSpeed2=0;
    for(auto p:instance.topology->freePoints)
    {
        const auto position=glm::dvec3(instance.position.Get(p))+instance.simulationOrigin;
        const glm::dvec3 velocity(instance.velocity.Get(p));
        const auto frameTravel=moving?glm::dvec3(motion*glm::dvec4(position,1))-position:glm::dvec3(0);
        instance.predictedTravel[p]=velocity*h-frameTravel;
        if(external)particleTravel2=std::max(particleTravel2,glm::dot(instance.predictedTravel[p],instance.predictedTravel[p]));
        if(!aerodynamics)continue;
        const auto relative=air-velocity;
        airSpeed2=std::max(airSpeed2,glm::dot(relative,relative));
        if(moving)
        {
            const auto flow=air-frameTravel/h;
            airSpeed2=std::max(airSpeed2,glm::dot(flow,flow));
        }
    }
    for(std::size_t pin=0;pin<instance.sampled.pins.size();++pin)
    {
        const auto particle=instance.mesh->pinnedParticles[pin];
        const auto position=instance.position.Get(particle);
        instance.predictedTravel[particle]=glm::dvec3(instance.sampled.pins[pin])-
            glm::dvec3(motion*glm::dvec4(glm::dvec3(position.x,position.y,position.z)+instance.simulationOrigin,1));
        if(external)particleTravel2=std::max(particleTravel2,glm::dot(instance.predictedTravel[particle],instance.predictedTravel[particle]));
    }
    for(std::size_t s=0;s<instance.sampled.spheres.size();++s)
        shapeTravel=std::max(shapeTravel,glm::distance(glm::dvec3(instance.sampled.spheres[s]),
            glm::dvec3(motion*glm::dvec4(glm::dvec3(instance.solved.spheres[s]),1)))+
            std::abs(double(instance.sampled.spheres[s].w-instance.solved.spheres[s].w)));
    if(!moving && !instance.topology->freePoints.empty())airSpeed2=std::max(airSpeed2,glm::dot(air,air));
    const double relativeAirSpeed=std::sqrt(airSpeed2)+wind.variation;
    const double airAcceleration=0.5*1.225/instance.settings.massPerArea*
        (instance.settings.dragCoefficient+instance.settings.liftCoefficient)*relativeAirSpeed*relativeAirSpeed;
    const double gravity=glm::length(glm::dvec3(instance.currentInput.gravityWorld))*std::abs(double(instance.settings.gravityScale));
    const double forceTravel=0.5*(airAcceleration+gravity)*h*h;
    // Constraint convergence depends on relative motion across each dynamic
    // edge. Uniform translation must not be divided by an unrelated tiny edge
    // in a fixed suspension patch. Manual proxy CCD retains its sweep bound.
    const bool local=SurfaceSolver(instance);
    // 直接由粒子驱动的碰撞面与检测用面一致。完整扫掠负责接触时刻，
    // 材料与风按边相对形变细分，无需把同一段刚性随动重复积分十六次。
    const bool directContact=!instance.mesh->hasSurfaceSkinning && external;
    const double contactTravel=std::sqrt(particleTravel2)+shapeTravel;
    double deformationSteps=0,collisionSteps=0,forceShapeSteps=0,maximumStrain=0;
    for(const auto& edge:instance.mesh->dynamicEdges)
    {
        const double limit=edge.restLength*(directContact?MaximumForceShapeTravelPerEdge:MaximumRelativeTravelPerEdge);
        const double relativeTravel=glm::length(instance.predictedTravel[edge.a]-instance.predictedTravel[edge.b])+forceTravel;
        forceShapeSteps=std::max(forceShapeSteps,relativeTravel/(edge.restLength*MaximumForceShapeTravelPerEdge));
        if(local)continue;
        deformationSteps=std::max(deformationSteps,relativeTravel/limit);
        const auto a=instance.position.Get(edge.a),b=instance.position.Get(edge.b);
        maximumStrain=std::max(maximumStrain,
            glm::length(glm::dvec3(a.x-b.x,a.y-b.y,a.z-b.z))/edge.restLength-1.0);
        if(!instance.sampled.spheres.empty())
            collisionSteps=std::max(collisionSteps,(contactTravel+forceTravel)/(directContact?edge.restLength:limit));
    }
    // 接触会在内部迭代中突变粒子速度；自定义气动力须及时重新取样，不能沿用碰撞前整 tick 的外力。
    // 重置后首批速度由静止姿态建立，尚不能用上一时刻的行程估计。
    const bool adaptiveContact=directContact && instance.hasVelocityHistory;
    const double contactSamples=adaptiveContact || instance.sampled.spheres.empty()?1.0:std::ceil(h*MinimumContactForceFrequency);
    // 若整组球（含胶囊端点）与粒子在某轴上的间隔超过预测总行程，
    // 远处形状不加密本 tick。这里只调整预算，实际微步仍做完整外形 CCD。
    if(!moving && collisionSteps>std::max(forceShapeSteps,contactSamples))
    {
        const double margin=contactTravel+2*forceTravel+ContactThickness(instance);
        const auto distant=[&](const std::vector<float>& axis,int k){
            double lo=std::numeric_limits<double>::max(),hi=-lo;
            for(const auto& sphere:instance.solved.spheres)
            {
                const double x=double(sphere[k])-instance.simulationOrigin[k];
                lo=std::min(lo,x-sphere.w);hi=std::max(hi,x+sphere.w);
            }
            return std::all_of(axis.begin(),axis.end(),[&](float x){return x<lo-margin;}) ||
                std::all_of(axis.begin(),axis.end(),[&](float x){return x>hi+margin;});
        };
        const auto& p=instance.position;
        if(distant(p.x,0) || distant(p.y,1) || distant(p.z,2))collisionSteps=0;
    }
    const auto forceSamples=std::ceil(std::max({forceShapeSteps,collisionSteps,contactSamples}));
    return {forceSamples,std::max(deformationSteps,maximumStrain/ConstraintStrainTarget)};
}
// 用已知的局部静止位置加世界坐标残量，避免大世界平移吞掉细小三角形的有效高度。
glm::vec3 LocalPoint(const Instance& i,const glm::mat4& root,glm::vec3 local,glm::vec3 world)
{
    const auto expected=glm::vec3(root*glm::vec4(local,1));
    return glm::vec3(glm::dvec3(root[3])-i.simulationOrigin+glm::dmat3(root)*glm::dvec3(local)+
        glm::dvec3(world-expected));
}

void Predict(Instance& instance,float alpha,float h,const WindVolume* sampledWind)
{
    VANS_PROFILE_SCOPE("Cloth::Aerodynamics",Vans::ProfileCategory::Physics);
    const auto count=instance.inverseMass.size();
    instance.particleVelocity.resize(count);
    const float retainedVelocity=std::pow(1-instance.settings.damping,60*h);
    const float exposure=instance.topology->windExposure;
    const bool moving=instance.sampled.root!=instance.solved.root;
    const auto motion=moving?glm::dmat4(instance.sampled.root)*glm::inverse(glm::dmat4(instance.solved.root)):glm::dmat4(1);
    const auto position=[&](std::uint32_t p){return instance.position.Get(p);};
    for(auto p:instance.topology->freePoints)
    {
        glm::vec3 frame(0);
        if(moving)
        {
            const auto world=glm::dvec4(glm::dvec3(position(p))+instance.simulationOrigin,1);
            frame=glm::vec3((motion*world-world)/double(h));
        }
        instance.particleVelocity[p]=frame+(instance.velocity.Get(p)-frame)*retainedVelocity;
    }
    // 首个固定步保留精确换算。后续运动学输入完全相同才复用已求得的局部挂点。
    const bool still=instance.diagnostics.steps && !moving && instance.sampled.pins==instance.solved.pins;
    for(std::size_t pin=0;pin<instance.sampled.pins.size();++pin)
    {
        const auto p=instance.mesh->pinnedParticles[pin];
        const auto target=still?position(p):LocalPoint(instance,instance.sampled.root,instance.mesh->pinnedLocalPositions[pin],
            instance.sampled.pins[pin]);
        instance.particleVelocity[p]=(target-position(p))/h;
        instance.predicted.Set(p,target);
    }
    // 面内阻尼沿边耗散。稀疏叠层额外耗散相邻点的横向速度差，抑制层间冲击。
    // 自由端按逆质量分摊，保持平移和动量，固定端按实际输入速度参与。
    if(instance.mesh->hasSurfaceSkinning && instance.settings.damping>0 && instance.settings.stretchStiffness>0)
    {
        const float stiffness=instance.settings.stretchStiffness;
        const float length=h*instance.settings.damping*std::sqrt(
            24000.f*stiffness*stiffness*stiffness/instance.settings.massPerArea);
        const float lateral=instance.collision.layers.empty()?0.f:
            1.f-std::exp(-960.f*instance.settings.damping*h);
        for(const auto& e:instance.mesh->dynamicEdges)
        {
            const auto a=e.a,b=e.b;
            const auto direction=position(a)-position(b);
            const auto relative=instance.particleVelocity[a]-instance.particleVelocity[b];
            const float l2=glm::dot(direction,direction);
            if(l2<=1.e-14f)continue;
            const float wa=instance.inverseMass[a],wb=instance.inverseMass[b];
            const float gain=length/(length+e.restLength);
            auto impulse=direction*(glm::dot(relative,direction)*gain/(l2*(wa+wb)));
            if(lateral>0)impulse=impulse*(1-lateral)+relative*(gain*lateral/(wa+wb));
            if(wa>0)instance.particleVelocity[a]-=wa*impulse;
            if(wb>0)instance.particleVelocity[b]+=wb*impulse;
        }
    }
    const auto gravity=glm::mix(instance.previousInput.gravityWorld,instance.currentInput.gravityWorld,alpha)*
        instance.settings.gravityScale;
    if(instance.settings.dragCoefficient==0 && instance.settings.liftCoefficient==0)
    {
        for(auto p:instance.topology->freePoints)
            instance.predicted.Set(p,position(p)+(instance.particleVelocity[p]+gravity*h)*h);
        return;
    }
    // 固定点仍贡献风速，只有整面都固定时才省略气动力累加。
    instance.aerodynamicForce.assign(count,glm::vec3(0));
    instance.aerodynamicSlope.assign(count,0);
    // 单微步时预算与预测使用相同的起点位置和时刻。细分和重试仍重新采样。
    const auto wind=sampledWind?*sampledWind:SampleWindVolume(instance,alpha);
    const auto& faces=instance.topology->strains;
    Cloth::Index first=0;
#if FOREST_CLOTH_AVX2
    if(instance.material.useSimd && Cloth::Batch::Available() &&
        count<=INT32_MAX/(sizeof(glm::vec3)/sizeof(float)) && instance.mesh->aerodynamicAreaScale.size()<=INT32_MAX)
    {
        const auto& areas=instance.mesh->aerodynamicAreaScale;
        const auto groups=Cloth::Index(faces.size()/8);
        Cloth::Batch::Aerodynamics(faces.data(),groups,instance.position,instance.particleVelocity.data(),
            wind.corners.data(),wind.minimum,wind.inverseExtent,areas.empty()?nullptr:areas.data(),exposure,
            instance.settings.dragCoefficient,instance.settings.liftCoefficient,
            instance.aerodynamicForce.data(),instance.aerodynamicSlope.data());
        first=8*groups;
    }
#endif
    for(;first<faces.size();++first)
    {
        const auto& tri=faces[first];
        const auto [a,b,c]=tri.points;
        auto normal=glm::cross(position(b)-position(a),position(c)-position(a));
        const float doubleArea=glm::length(normal);
        if(doubleArea<=1.0e-12f) continue;
        normal/=doubleArea;
        const auto airVelocity=wind.At((position(a)+position(b)+position(c))/3.0f);
        const auto relative=airVelocity-(instance.particleVelocity[a]+instance.particleVelocity[b]+instance.particleVelocity[c])/3.0f;
        const float speed=glm::length(relative);
        if(speed<=1.0e-6f) continue;
        const auto direction=relative/speed;
        const float cosine=glm::dot(normal,direction);
        const float areaScale=instance.mesh->aerodynamicAreaScale.empty()?1.f:instance.mesh->aerodynamicAreaScale[tri.face];
        const float densityArea=0.25f*1.225f*doubleArea*areaScale*exposure;
        const float drag=instance.settings.dragCoefficient,lift=instance.settings.liftCoefficient;
        const auto force=densityArea*speed*speed*(drag*std::abs(cosine)*direction+lift*cosine*(normal-direction*cosine));
        // Lump the velocity derivative to vertices and solve its local linear
        // damping implicitly. This preserves the physical mass and fixed tick
        // while preventing fine tessellation from amplifying explicit drag.
        const float slope=densityArea*speed*(2*drag*std::abs(cosine)+lift);
        for(auto p:{a,b,c})
        {
            instance.aerodynamicForce[p]+=force/3.0f;
            instance.aerodynamicSlope[p]+=slope/3.0f;
        }
    }
    for(auto p:instance.topology->freePoints)
    {
        const float inverse=instance.inverseMass[p];
        const auto air=instance.aerodynamicForce[p]*(inverse/(1+h*inverse*instance.aerodynamicSlope[p]));
        instance.predicted.Set(p,position(p)+(instance.particleVelocity[p]+(gravity+air)*h)*h);
    }
}

struct CapsuleSupport { glm::vec3 center;float radius; };
CapsuleSupport ClosestCapsuleSupport(const glm::vec3& point,const glm::vec4& a,const glm::vec4& b,float thickness)
{
    const auto ab=glm::vec3(b-a);const float square=glm::dot(ab,ab);
    float t=b.w>a.w?1.0f:0.0f;
    if(square>1.0e-12f)
    {
        const float length=std::sqrt(square),slope=(b.w-a.w)/length;
        const auto axis=ab/length,offset=point-glm::vec3(a);
        const float along=glm::dot(offset,axis),radial=glm::length(offset-axis*along);
        t=slope>=1?1.0f:slope<=-1?0.0f:
            glm::clamp((along+slope*radial/std::sqrt(1-slope*slope))/length,0.0f,1.0f);
    }
    return {glm::mix(glm::vec3(a),glm::vec3(b),t),glm::mix(a.w,b.w,t)+thickness};
}

// 创建初始姿态时先分离深嵌的自由点，再交给特征连续检测。
void ProjectInitialParticles(Instance& instance,const VansClothFrameInput& input,std::vector<glm::vec3>& positions)
{
    if(input.spheresWorld.empty() && input.capsuleSpherePairs.empty())return;
    const auto project=[&](glm::vec3& point,const glm::vec3& center,float radius)
    {
        const auto delta=point-center;const float distance=glm::length(delta);
        if(distance>=radius)return;
        point=center+(distance>1.0e-8f?delta/distance:glm::vec3(0,0,1))*radius;
        ++instance.diagnostics.contacts;

    };
    for(unsigned iteration=0;iteration<3;++iteration)
        for(std::size_t particle=0;particle<positions.size();++particle)
        {
            if(instance.mesh->initialWorldParticles[particle].w==0)continue;
            auto& point=positions[particle];
            for(const auto& sphere:input.spheresWorld)project(point,glm::vec3(sphere),sphere.w+ContactThickness(instance));
            for(std::size_t capsule=0;capsule<input.capsuleSpherePairs.size();capsule+=2)
            {
                const auto& a=input.spheresWorld[input.capsuleSpherePairs[capsule]];
                const auto& b=input.spheresWorld[input.capsuleSpherePairs[capsule+1]];
                const auto support=ClosestCapsuleSupport(point,a,b,ContactThickness(instance));
                project(point,support.center,support.radius);
            }
        }
}

void BuildRestPositions(Instance& instance,const VansClothFrameInput& input,std::vector<glm::vec3>& positions)
{
    positions.resize(instance.mesh->initialWorldParticles.size());
    VansClothRestPositions(*instance.mesh,input.rootWorld,positions);
    for(std::size_t pin=0;pin<input.pinnedWorld.size();++pin)
        positions[instance.mesh->pinnedParticles[pin]]=input.pinnedWorld[pin];
    ProjectInitialParticles(instance,input,positions);
}

void Reset(Instance& instance,const VansClothFrameInput& input,VansClothResetReason reason)
{
    BuildRestPositions(instance,input,instance.pending);
    instance.simulationOrigin=glm::dvec3(input.rootWorld[3]);
    for(std::uint32_t p=0;p<instance.pending.size();++p)
    {
        instance.position.Set(p,LocalPoint(instance,input.rootWorld,instance.mesh->simulationRestLocalPositions[p],
            instance.pending[p]));
        instance.velocity.Set(p,glm::vec3(0));
    }
    instance.previousLocal=instance.position;
    instance.solved.root=input.rootWorld;instance.solved.pins=input.pinnedWorld;instance.solved.spheres=input.spheresWorld;
    instance.integrationStart=instance.solved;
    instance.previousInput=instance.currentInput=input;
    instance.collision.active.clear();
    instance.hasVelocityHistory=false;
    instance.initialized=true;instance.everEnabled=true;instance.diagnostics.resetReason=reason;
}

bool ValidateFrameInput(const Instance& instance,const VansClothFrameInput& input,std::string& error)
{
    if(!input.enabled || !input.dependenciesAvailable)return true;
    for(int column=0;column<4;++column)for(int row=0;row<4;++row)
        if(!std::isfinite(input.rootWorld[column][row])){error="Cloth root pose is nonfinite";return false;}
    const auto scale=Scale(input.rootWorld);
    if(!Finite(scale)||glm::any(glm::lessThanEqual(scale,glm::vec3(1.0e-6f)))||
        glm::any(glm::greaterThan(glm::abs(scale-instance.mesh->initialScale),1.0e-4f*glm::max(scale,glm::vec3(1)))))
    {error="Cloth root scale changed; rebuild the instance before advancing";return false;}
    glm::mat3 axes(input.rootWorld);for(int c=0;c<3;++c)axes[c]/=scale[c];
    if(glm::determinant(axes)<=0||std::abs(glm::dot(axes[0],axes[1]))>1.0e-4f||
        std::abs(glm::dot(axes[0],axes[2]))>1.0e-4f||std::abs(glm::dot(axes[1],axes[2]))>1.0e-4f)
    {error="Cloth root pose is reflected or sheared";return false;}
    if(!Finite(input.gravityWorld)||!Finite(input.gravityWorld*instance.settings.gravityScale)||
        !Vans::ValidateWindSample(input.wind,error)||input.pinnedWorld.size()!=instance.mesh->pinnedParticles.size()||
        input.spheresWorld.size()>32||input.capsuleSpherePairs.size()>64||input.capsuleSpherePairs.size()%2)
    {error="Cloth frame input has invalid environment, pin count or collision budget";return false;}
    for(const auto& pin:input.pinnedWorld)if(!Finite(pin)){error="Cloth pin is nonfinite";return false;}
    for(const auto& sphere:input.spheresWorld)
        if(!Finite(glm::vec3(sphere))||!std::isfinite(sphere.w)||sphere.w<=0||!std::isfinite(sphere.w+ContactThickness(instance)))
        {error="Cloth collision sphere is invalid";return false;}
    for(auto index:input.capsuleSpherePairs)if(index>=input.spheresWorld.size())
    {error="Cloth capsule endpoint is outside the sphere input";return false;}
    if(input.spheresWorld.empty() && input.capsuleSpherePairs.empty())return true;
    for(std::size_t p=0;p<input.pinnedWorld.size();++p)
    {
        const auto point=input.pinnedWorld[p];
        const auto tolerance=std::max(1.0e-4f,ContactThickness(instance)*0.01f);
        for(const auto& sphere:input.spheresWorld)
            if(glm::distance(point,glm::vec3(sphere))<sphere.w+ContactThickness(instance)-tolerance)
            {error="Cloth pin "+std::to_string(p)+" intersects a collision sphere; fix the pin or proxy configuration";return false;}
        for(std::size_t c=0;c<input.capsuleSpherePairs.size();c+=2)
        {
            const auto support=ClosestCapsuleSupport(point,input.spheresWorld[input.capsuleSpherePairs[c]],
                input.spheresWorld[input.capsuleSpherePairs[c+1]],ContactThickness(instance));
            if(glm::distance(point,support.center)<support.radius-tolerance)
            {error="Cloth pin "+std::to_string(p)+" intersects a collision capsule; fix the pin or proxy configuration";return false;}
        }
    }
    return true;
}

void LocalSpheres(const Instance& instance,const KinematicSample& sample,std::vector<glm::vec4>& output)
{
    output.resize(sample.spheres.size());
    for(std::size_t i=0;i<output.size();++i)
        output[i]=glm::vec4(glm::vec3(glm::dvec3(sample.spheres[i])-instance.simulationOrigin),sample.spheres[i].w);
}

// 固定轴只决定悬挂方向。质量加权求最贴近当前预测的摆角，再以隐式柔度抑制粗代理的
// 局部扭转。固定带的弯曲另作整体投影。修正与其他材料项一起进入完整的接触复查。
void ProjectSuspension(Instance& s,float dt)
{
    const auto& t=*s.topology;
    const float bend=s.settings.bendStiffness;
    if(t.suspensionWeight<=0 || bend<=0)return;
    const glm::mat3 rotation=glm::mat3_cast(Rotation(s.sampled.root));
    const auto& rest=s.mesh->cookParticles;
    const auto axis=rotation*t.suspensionAxis;
    glm::dvec3 center(0.),current(0.);
    double mass=0;
    for(auto p:t.suspended)
    {
        const double m=1./s.inverseMass[p];
        center+=m*glm::dvec3(rest[p]);current+=m*glm::dvec3(s.predicted.Get(p));mass+=m;
    }
    if(!(mass>0))return;
    // 消除平移自由度，不以硬锚点拉直吊挂区的褶皱。
    const auto origin=glm::vec3(center/mass),pivot=glm::vec3(current/mass);
    const auto arm=[&](Cloth::Index p){return rotation*(glm::vec3(rest[p])-origin);};
    double cosine=0,sine=0;
    for(auto p:t.suspended)
    {
        const auto r=arm(p),v=s.predicted.Get(p)-pivot;
        cosine+=double(glm::dot(r-axis*glm::dot(axis,r),v))/s.inverseMass[p];
        sine+=double(glm::dot(glm::cross(axis,r),v))/s.inverseMass[p];
    }
    if(cosine*cosine+sine*sine<1.e-20)return;
    const auto turn=glm::mat3_cast(glm::angleAxis(float(std::atan2(sine,cosine)),axis))*rotation;
    const float k=1500.f*t.suspensionWeight*bend*bend*bend*dt*dt/s.settings.massPerArea;
    const float decay=k/(1+k);
    for(auto p:t.suspended)
    {
        const auto goal=pivot+turn*(glm::vec3(rest[p])-origin);
        s.predicted.Add(p,(goal-s.predicted.Get(p))*decay);
    }
    // 挂边被粗化为近共线固定带后，以自由区相对固定带的整体摆角恢复跨层抗弯。
    // 梯度沿转轴切线，既不限制沿轴滑动，也不给固定点写入位移。
    const auto anchor=s.mesh->pinnedParticles.front();
    const auto center0=glm::vec3(rest[anchor]),center1=s.predicted.Get(anchor);
    double inertia=0,torque=0;
    for(auto p:t.freePoints)
    {
        const auto tangent=glm::cross(axis,s.predicted.Get(p)-center1);
        inertia+=glm::dot(tangent,tangent)/s.inverseMass[p];
        torque+=glm::dot(tangent,rotation*(glm::vec3(rest[p])-center0))/s.inverseMass[p];
    }
    const float angle=float(torque/std::max(inertia,1.e-12))*(k/(320+k));
    for(auto p:t.freePoints)
        s.predicted.Add(p,angle*glm::cross(axis,s.predicted.Get(p)-center1));
}

bool AdvanceSegment(Instance& s,double tickStart,double h,double t0,double t1,double previousTime,
    double frameDelta,unsigned depth,VansClothStepObserver* observer,const WindVolume* sampledWind=nullptr)
{
    const double sampleTime=tickStart+h*t1;
    const float alpha=frameDelta>0?float(std::clamp((sampleTime-previousTime)/frameDelta,0.0,1.0)):1.f;
    const auto& a=s.integrationStart;const auto& b=s.integrationTarget;
    InterpolateKinematics(a.root,a.pins,a.spheres,b.root,b.pins,b.spheres,float(t1),s.sampled);
    const float dt=float(h*(t1-t0));
    Predict(s,alpha,dt,sampledWind);
    auto& d=s.diagnostics;
    auto& collision=s.collision;
    LocalSpheres(s,s.solved,collision.from);
    LocalSpheres(s,s.sampled,collision.to);
    s.material.Begin(*s.topology,s.settings,dt);
    // 两侧都有相对支撑的薄层按双层截面校正弯曲柔度。
    if(!collision.layers.empty())s.material.bend*=.25f;
    auto attempt=[&](){
        {
            VANS_PROFILE_SCOPE("Cloth::Material",Vans::ProfileCategory::Physics);
            ProjectSuspension(s,dt);
            // 没有跨面拉力的代理不重复整遍应变和弯曲。残余伸长由局部边约束处理。
            unsigned passes=SurfaceSolver(s) && s.topology->transfers.empty()?1:2;
            for(unsigned k=0;k<passes;++k)
            {
                if(!s.material.Sweep(*s.topology,s.inverseMass,s.predicted,d.diagnostic,
                    s.mesh->hasSurfaceSkinning?&s.position:nullptr))return false;
                Cloth::LimitTethers(*s.topology,s.predicted);++d.materialSweeps;
                // 面内应变未收敛时补扫，避免强风启动时局部伸长集中在固定边附近。
                if(k==1 && collision.from.empty() && !s.mesh->hasSurfaceSkinning && s.material.stretch>0)
                    for(const auto& edge:s.mesh->dynamicEdges)
                    {
                        const auto delta=s.predicted.Get(edge.a)-s.predicted.Get(edge.b);
                        if(glm::dot(delta,delta)>1.02f*1.02f*edge.restLength*edge.restLength)
                        {passes=5;break;}
                    }
            }
        }
        {
            VANS_PROFILE_SCOPE("Cloth::Contact",Vans::ProfileCategory::Physics);
            if(!collision.Resolve(*s.mesh,*s.topology,s.settings,s.inverseMass,s.currentInput.capsuleSpherePairs,
                s.position,s.predicted,dt,d,d.diagnostic))return false;
        }
        for(auto p:s.topology->freePoints)if(!Finite(s.predicted.Get(p)) ||
            !Finite((s.predicted.Get(p)-s.position.Get(p))/dt))
        {d.diagnostic="Nonfinite Cloth motion at particle "+std::to_string(p);return false;}
        return true;
    };
    if(!attempt())
    {
        if(depth>=3 || d.retries>=32)return false;
        ++d.retries;d.diagnostic.clear();
        const auto mid=(t0+t1)*.5;
        return AdvanceSegment(s,tickStart,h,t0,mid,previousTime,frameDelta,depth+1,observer) &&
            AdvanceSegment(s,tickStart,h,mid,t1,previousTime,frameDelta,depth+1,observer);
    }
    for(auto p:s.topology->freePoints)s.velocity.Set(p,(s.predicted.Get(p)-s.position.Get(p))/dt);
    if(observer)observer->Accepted(s.currentInput.instance,tickStart+h*t0,sampleTime,s.simulationOrigin,
        s.solved.root,s.sampled.root,s.position,s.predicted);
    std::swap(s.position,s.predicted);s.solved=s.sampled;
    ++d.microsteps;
    return true;
}

void AdvanceInstance(Instance& instance,std::uint32_t ticks,double simulationStart,
    double previousFrameTime,double frameDelta,double h,VansClothStepObserver* observer)
{
    VANS_PROFILE_SCOPE("Cloth::AdvanceInstance",Vans::ProfileCategory::Physics);
    auto& d=instance.diagnostics;
    for(std::uint32_t tick=0;tick<ticks;++tick)
    {
        const double tickStart=simulationStart+h*tick,tickTime=tickStart+h;
        const float endAlpha=frameDelta>0?float(std::clamp((tickTime-previousFrameTime)/frameDelta,0.0,1.0)):1.f;
        WindVolume wind;
        const auto work=RequiredWork(instance,endAlpha,h,wind);
        auto reject=[&](){
            d.state=VansClothInstanceState::Failed;d.unconsumedSeconds=h*(ticks-tick);
            instance.initialized=false;instance.registered=false;
        };
        const auto required=std::ceil(std::max(work.samples,work.material));
        if(!std::isfinite(work.samples) || !std::isfinite(work.material) ||
            required>MaximumIntegrationSteps)
        {
            d.diagnostic="Cloth integration budget exceeded: required="+std::to_string(required);
            reject();return;
        }
        const auto samples=std::max(1u,std::uint32_t(work.samples));
        const bool coupled=!SurfaceSolver(instance) || !instance.topology->transfers.empty();
        const double minimum=instance.mesh->hasSurfaceSkinning && coupled &&
            instance.currentInput.wind.speedMetersPerSecond>0?2.:1.;
        // 每个外力采样端点都在积分网格上。只用本 tick 的运动界与材料残差，
        // 避免短暂的局部极值抬高随后数秒所有材料扫描及接触检查的次数。
        const auto microsteps=samples*std::uint32_t(std::ceil(std::max(minimum,required)/samples));
        if(microsteps>MaximumIntegrationSteps)
        {d.diagnostic="Cloth integration budget exceeded after subdivision";reject();return;}
        instance.integrationStart=instance.solved;instance.integrationTarget=instance.sampled;
        if(tick+1==ticks)instance.previousLocal=instance.position;
        for(unsigned step=0;step<microsteps;++step)
        {
            if(!AdvanceSegment(instance,tickStart,h,double(step)/microsteps,double(step+1)/microsteps,
                previousFrameTime,frameDelta,0,observer,microsteps==1?&wind:nullptr))
            {reject();return;}
        }
        d.substeps+=samples;
        float peak=1;
        for(const auto& edge:instance.mesh->dynamicEdges)
        {
            const auto delta=instance.position.Get(edge.a)-instance.position.Get(edge.b);
            peak=std::max(peak,glm::dot(delta,delta)/(edge.restLength*edge.restLength));
        }
        d.maximumStrain=std::max(d.maximumStrain,std::sqrt(peak)-1);
        ++d.steps;
        instance.hasVelocityHistory=true;
    }
    d.scratchBytes=instance.collision.Bytes()+instance.predicted.x.capacity()*3*sizeof(float)+
        instance.material.bridge.capacity()*sizeof(float)+
        instance.material.membrane.capacity()*sizeof(glm::vec3)+instance.material.bending.capacity()*sizeof(float)+
        instance.aerodynamicForce.capacity()*sizeof(glm::vec3)+instance.aerodynamicSlope.capacity()*sizeof(float)+
        instance.particleVelocity.capacity()*sizeof(glm::vec3)+instance.predictedTravel.capacity()*sizeof(glm::dvec3)+
        instance.rounding.capacity()*sizeof(Instance::Cell);
}
// 模型空间 FP16 舍入可能把边中点或面内部送入碰撞体。对接近的整面求出分离平面，
// 每个自由点在相邻量化格中选满足所有平面的最近值。物理位置、固定点和碰撞厚度不变。
bool ResolveRounding(Instance& s,Cloth::Points& pose)
{
    const auto& input=s.currentInput;
    if(input.spheresWorld.empty() || s.mesh->hasSurfaceSkinning)return false;
    const auto inverse=glm::inverse(input.rootWorld);
    const auto thickness=ContactThickness(s);
    const auto world=[&](Cloth::Index i){return glm::vec3(s.simulationOrigin+glm::dvec3(pose.Get(i)));};
    auto& cells=s.rounding;
    cells.resize(s.inverseMass.size());
    float band=0;
    for(auto p:s.topology->freePoints)
    {
        auto& cell=cells[p];cell.allowed=(1u<<27)-1;cell.snap=false;
        const auto v=world(p),local=glm::vec3(inverse*glm::vec4(v,1));
        for(int k=0;k<3;++k)
        {
            const auto bits=glm::packHalf1x16(local[k]);
            cell.nearest[k]=glm::unpackHalf1x16(bits);
            const int step=(bits&0x8000)?-1:1;
            const bool zero=(bits&0x7fff)==0;
            cell.lower[k]=glm::unpackHalf1x16(static_cast<std::uint16_t>(zero?0x8001:bits-step));
            cell.upper[k]=glm::unpackHalf1x16(static_cast<std::uint16_t>(zero?1:bits+step));
        }
        const auto error=glm::vec3(input.rootWorld*glm::vec4(cell.nearest,1))-v;
        band=std::max(band,glm::dot(error,error));
    }
    constexpr float guard=2.e-5f;
    band=std::sqrt(band)+guard;
    const auto rounded=[&](const Instance::Cell& cell,unsigned mask){
        glm::vec3 v;
        for(int k=0;k<3;++k,mask/=3)
            v[k]=(mask%3==0?cell.nearest:mask%3==1?cell.lower:cell.upper)[k];
        return glm::vec3(input.rootWorld*glm::vec4(v,1));
    };
    const auto constrain=[&](glm::vec4 a,glm::vec4 b){
        const auto lo=glm::min(glm::vec3(a)-a.w,glm::vec3(b)-b.w)-(thickness+band);
        const auto hi=glm::max(glm::vec3(a)+a.w,glm::vec3(b)+b.w)+(thickness+band);
        for(const auto& tri:s.topology->strains)
        {
            const auto [i,j,k]=tri.points;
            const auto u=world(i),v=world(j),w=world(k);
            if(glm::any(glm::greaterThan(glm::min(u,glm::min(v,w)),hi)) ||
                glm::any(glm::lessThan(glm::max(u,glm::max(v,w)),lo)))continue;
            const Cloth::Features vertices{glm::dvec4(u,0),glm::dvec4(v,0),glm::dvec4(w,0),glm::dvec4(a),glm::dvec4(b)};
            const auto q=Cloth::Closest(Cloth::Pair::FaceCapsule,vertices,thickness);
            if(q.gap>band || glm::dot(q.delta,q.delta)==0)continue;
            const auto normal=glm::normalize(q.delta);
            const auto limit=std::max(glm::dot(normal,glm::dvec3(a))+a.w,glm::dot(normal,glm::dvec3(b))+b.w)+thickness+guard;
            for(auto p:tri.points)if(s.inverseMass[p]>0)
            {
                auto& cell=cells[p];
                if(glm::dot(normal,glm::dvec3(world(p)))<limit)cell.snap=true;
                for(unsigned mask=0;mask<27;++mask)if(cell.allowed&(1u<<mask))
                    if(glm::dot(normal,glm::dvec3(rounded(cell,mask)))<limit)
                        cell.allowed&=~(1u<<mask);
            }
        }
    };
    const auto& caps=input.capsuleSpherePairs;
    for(std::size_t i=0;i<caps.size();i+=2)
        constrain(input.spheresWorld[caps[i]],input.spheresWorld[caps[i+1]]);
    for(std::size_t i=0;i<input.spheresWorld.size();++i)
        if(std::find(caps.begin(),caps.end(),i)==caps.end())constrain(input.spheresWorld[i],input.spheresWorld[i]);
    bool changed=false;
    for(auto p:s.topology->freePoints)
    {
        const auto& cell=cells[p];
        if((cell.allowed&1u) && !cell.snap)continue;
        const auto raw=world(p);
        auto choice=raw;
        float best=(std::numeric_limits<float>::max)();
        for(unsigned mask=0;mask<27;++mask)if(cell.allowed&(1u<<mask))
        {
            const auto candidate=rounded(cell,mask);
            const auto delta=candidate-raw;
            const float cost=glm::dot(delta,delta);
            if(cost<best){choice=candidate;best=cost;}
        }
        if(choice!=raw)
        {
            pose.Set(p,glm::vec3(glm::dvec3(choice)-s.simulationOrigin));
            changed=true;
        }
    }
    return changed;
}

void BuildPresentation(Instance& instance,float alpha)
{
    if(!instance.registered)return;
    const auto& input=instance.currentInput;
    const auto& start=instance.integrationStart;
    const bool sameRoot=input.rootWorld==start.root && input.rootWorld==instance.solved.root;
    VANS_PROFILE_SCOPE(sameRoot?"Cloth::PresentationStaticRoot":"Cloth::PresentationRootMotion",Vans::ProfileCategory::Physics);
    const auto n=std::uint32_t(instance.inverseMass.size());
    auto& out=instance.pending;
    out.resize(n);
    const auto origin=instance.simulationOrigin;
    // 恰在已完成的 tick 边界，且外部目标没有变化时，直接复用已通过接触检查的姿态。
    const bool exact=alpha==0 && sameRoot && input.pinnedWorld==start.pins && input.spheresWorld.empty() &&
        instance.diagnostics.resetReason==VansClothResetReason::None;
    if(exact)
    {
        for(std::uint32_t p=0;p<n;++p)out[p]=glm::vec3(origin+glm::dvec3(instance.previousLocal.Get(p)));
    }
    else
    {
        // 沿用根空间插值，在原点附近运算。展示修正只用工作副本，不改变速度及当前物理态。
        const auto root=glm::dmat4(input.rootWorld);
        const auto a=sameRoot?glm::dmat4(1):root*glm::inverse(glm::dmat4(start.root));
        const auto b=sameRoot?glm::dmat4(1):root*glm::inverse(glm::dmat4(instance.solved.root));
        const auto reframe=[&](const glm::dmat4& m,glm::vec3 point){
            if(sameRoot)return point;
            return glm::vec3(glm::dvec3(m*glm::dvec4(glm::dvec3(point)+origin,1))-origin);
        };
        auto& before=instance.presentationStart;
        auto& display=instance.predicted;
        before.Resize(n);
        for(std::uint32_t p=0;p<n;++p)
        {
            const auto x=reframe(a,instance.previousLocal.Get(p)),y=reframe(b,instance.position.Get(p));
            before.Set(p,x);display.Set(p,glm::mix(x,y,alpha));
        }
        for(std::uint32_t i=0;i<input.pinnedWorld.size();++i)
            display.Set(instance.mesh->pinnedParticles[i],LocalPoint(instance,input.rootWorld,
                instance.mesh->pinnedLocalPositions[i],input.pinnedWorld[i]));
        auto& c=instance.collision;
        c.from.resize(input.spheresWorld.size());c.to.resize(input.spheresWorld.size());
        for(std::uint32_t i=0;i<input.spheresWorld.size();++i)
        {
            const auto s=start.spheres[i],e=input.spheresWorld[i];
            c.from[i]=glm::vec4(glm::vec3(glm::dvec3(a*glm::dvec4(glm::dvec3(s),1))-origin),s.w);
            c.to[i]=glm::vec4(glm::vec3(glm::dvec3(e)-origin),e.w);
        }
        for(std::uint32_t p=0;p<n;++p)out[p]=display.Get(p);
        auto& d=instance.diagnostics;
        const auto resolve=[&]{
            return c.Resolve(*instance.mesh,*instance.topology,instance.settings,instance.inverseMass,
                input.capsuleSpherePairs,before,display,0,d,d.diagnostic);
        };
        bool valid=resolve();
        // 移动到相邻格也可能引起新的自接触。复查后重新选择量化值，所有修正均走同一路径。
        for(int pass=0;valid && pass<3 && ResolveRounding(instance,display);++pass)valid=resolve();
        if(!valid)
        {
            d.state=VansClothInstanceState::Failed;
            d.diagnostic="Cloth presentation: "+d.diagnostic;
            instance.registered=false;instance.initialized=false;
            return;
        }
        for(std::uint32_t p=0;p<n;++p)
        {
            const auto v=display.Get(p);
            if(v!=out[p])
            {
                ++d.presentationCorrections;
                d.maximumPresentationCorrection=std::max(d.maximumPresentationCorrection,glm::distance(v,out[p]));
            }
            out[p]=glm::vec3(origin+glm::dvec3(v));
        }
    }
    for(std::uint32_t pin=0;pin<instance.mesh->pinnedParticles.size();++pin)
        out[instance.mesh->pinnedParticles[pin]]=input.pinnedWorld[pin];
}

}

struct VansClothWorld::Impl
{
    Vans::VansGenerationPool<std::unique_ptr<Instance>> instances;
    std::map<std::uint64_t,std::shared_ptr<const VansClothTopology>> topologies;
    VansClothWorldDiagnostics diagnostics;
    double frameTime=0,simulationTime=0,accumulator=0;
    double fixedTimeStep=0;
    std::vector<std::pair<std::uint32_t,std::uint32_t>> inputIdentities;
    std::vector<Vans::VansJobSystem::Job> instanceJobs;
    struct AdvanceWork
    {
        std::uint32_t ticks;
        double start,previousFrameTime,dt,h;
        float alpha;
        VansClothStepObserver* observer;
    } work{};
    std::vector<Instance*> activeWork;
    bool failed=false,framePending=false;
    std::uint32_t pendingTicks=0;
    std::shared_ptr<Vans::VansJobGroup> jobs;

    Instance* Find(VansClothInstanceHandle handle)
    {auto* slot=instances.Resolve(handle);return slot?slot->get():nullptr;}

    void Fail(const std::string& error)
    {
        failed=true;
        instances.ForEach([&](auto,const std::unique_ptr<Instance>& instance)
        {
            instance->registered=false;
            instance->initialized=false;
            instance->diagnostics.state=VansClothInstanceState::Failed;
            instance->diagnostics.diagnostic=error;
        });
        diagnostics.activeInstances=0;
    }
};

VansClothWorld::VansClothWorld():m_Impl(std::make_unique<Impl>()){}
VansClothWorld::~VansClothWorld(){Clear();}

VansClothInstanceHandle VansClothWorld::Create(std::shared_ptr<const VansClothPreparedMesh> mesh,
    const VansClothSettings& settings,std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();error.clear();
    if(m_Impl->framePending){error="Cloth creation is not allowed while a frame is in flight";return {};}
    if(!mesh||mesh->cookParticles.empty()||mesh->particleTriangles.empty()||!std::isfinite(mesh->minimumEdgeLength)||
        mesh->minimumEdgeLength<=0||!VansValidateClothSettings(settings,error))
    {if(error.empty())error="Cloth requires a complete prepared mesh";return {};}
    auto key=Vans::ContinueMemoryFnv1a64(Vans::VANS_FNV1A64_OFFSET_BASIS,mesh->geometryFingerprint.data(),mesh->geometryFingerprint.size());
    key=Vans::ContinueMemoryFnv1a64(key,&mesh->initialScale,sizeof(mesh->initialScale));
    key=Vans::ContinueMemoryFnv1a64(key,mesh->pinnedParticles.data(),mesh->pinnedParticles.size()*sizeof(std::uint32_t));
    key=Vans::ContinueMemoryFnv1a64(key,mesh->originalToParticle.data(),mesh->originalToParticle.size()*sizeof(std::uint32_t));
    key=Vans::ContinueMemoryFnv1a64(key,mesh->particleTriangles.data(),mesh->particleTriangles.size()*sizeof(std::uint32_t));
    for(const auto& binding:mesh->surfaceEmbeddings)
    {
        key=Vans::ContinueMemoryFnv1a64(key,binding.particles.data(),binding.particles.size()*sizeof(std::uint32_t));
        key=Vans::ContinueMemoryFnv1a64(key,&binding.weights.x,3*sizeof(float));
        key=Vans::ContinueMemoryFnv1a64(key,&binding.restOffset.x,3*sizeof(float));
    }
    auto instance=std::make_unique<Instance>();
    instance->settings=settings;
    const auto count=mesh->cookParticles.size();
    instance->inverseMass.reserve(count);instance->position.Resize(count);
    instance->velocity.Resize(count);instance->predicted.Resize(count);
    for(const auto& p:mesh->cookParticles)
    {
        const double inverseMass=double(p.w)*mesh->massPerArea/settings.massPerArea;
        if(!std::isfinite(inverseMass)||inverseMass>(std::numeric_limits<float>::max)()||
            (inverseMass>0 && inverseMass<(std::numeric_limits<float>::min)()))
        {error="Cloth massPerArea exceeds the prepared mesh's supported inverse-mass range";return {};}
        instance->inverseMass.push_back(float(inverseMass));
    }
    if(const auto found=m_Impl->topologies.find(key);found!=m_Impl->topologies.end())
        instance->topology=found->second;
    else
    {
        auto topology=std::make_shared<VansClothTopology>();
        if(!VansBuildClothTopology(*mesh,*topology,error))return {};
        m_Impl->topologies.emplace(key,topology);
        instance->topology=std::move(topology);
    }
    instance->mesh=std::move(mesh);
    instance->collision.PrepareFolds(*instance->mesh,*instance->topology,instance->inverseMass,SelfCollisionDistance(*instance));
    for(const auto& p:instance->mesh->initialWorldParticles)instance->presentation.emplace_back(p.x,p.y,p.z);
    return m_Impl->instances.Emplace(std::move(instance));
}

bool VansClothWorld::Destroy(VansClothInstanceHandle handle)
{
    VANS_ASSERT_MAIN_THREAD();if(m_Impl->framePending)return false;
    if(!m_Impl->instances.Release(handle)) return false;
    for(auto it=m_Impl->topologies.begin();it!=m_Impl->topologies.end();)
        if(it->second.use_count()==1) it=m_Impl->topologies.erase(it);else ++it;
    return true;
}

bool VansClothWorld::ValidateSettings(VansClothInstanceHandle handle,const VansClothSettings& settings,std::string& error) const
{
    VANS_ASSERT_MAIN_THREAD();error.clear();
    if(m_Impl->framePending){error="Cloth settings cannot change while a frame is in flight";return false;}
    const auto* instance=m_Impl->Find(handle);
    if(!instance){error="Cloth instance handle is stale";return false;}
    if(m_Impl->failed){error="Cloth World requires rebuilding after a backend failure";return false;}
    if(!VansValidateClothSettings(settings,error))return false;
    if(instance->settings.massPerArea==settings.massPerArea)return true;
    for(const auto& particle:instance->mesh->cookParticles)
    {
        const double inverseMass=double(particle.w)*instance->mesh->massPerArea/settings.massPerArea;
        if(!std::isfinite(inverseMass)||inverseMass>(std::numeric_limits<float>::max)()||
            (inverseMass>0 && inverseMass<(std::numeric_limits<float>::min)()))
        {error="Cloth massPerArea exceeds the prepared mesh's supported inverse-mass range";return false;}
    }
    return true;
}

bool VansClothWorld::ApplySettings(VansClothInstanceHandle handle,const VansClothSettings& settings,std::string& error)
{
    if(!ValidateSettings(handle,settings,error))return false;
    auto* instance=m_Impl->Find(handle);
    if(instance->settings.massPerArea!=settings.massPerArea)
    {
        for(std::uint32_t p=0;p<instance->inverseMass.size();++p)
            instance->inverseMass[p]=float(double(instance->mesh->cookParticles[p].w)*instance->mesh->massPerArea/settings.massPerArea);
    }
    const bool update=instance->settings.selfCollisionDistance!=settings.selfCollisionDistance ||
        instance->settings.massPerArea!=settings.massPerArea;
    instance->settings=settings;
    if(update)instance->collision.PrepareFolds(*instance->mesh,*instance->topology,
        instance->inverseMass,SelfCollisionDistance(*instance));
    return true;
}

bool VansClothWorld::ValidateInput(const VansClothFrameInput& input,std::string& error) const
{
    VANS_ASSERT_MAIN_THREAD();error.clear();
    if(m_Impl->framePending){error="Cloth input validation requires a completed frame";return false;}
    const auto* instance=m_Impl->Find(input.instance);
    if(!instance){error="Cloth input validation requires a live instance";return false;}
    return ValidateFrameInput(*instance,input,error);
}

bool VansClothWorld::BeginAdvance(double dt,double h,std::uint32_t maximumSteps,
    const std::vector<VansClothFrameInput>& inputs,std::string& error,VansClothStepObserver* observer)
{
    VANS_ASSERT_MAIN_THREAD();VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderPrep);
    VANS_PROFILE_SCOPE("Cloth::BeginAdvance",Vans::ProfileCategory::Physics);
    error.clear();auto& world=*m_Impl;
    if(world.framePending){error="Previous Cloth frame has not been completed";return false;}
    if(world.failed){error="Cloth World requires rebuilding after a backend failure";return false;}
    if(!std::isfinite(dt)||dt<0||!std::isfinite(world.frameTime+dt)||!std::isfinite(world.accumulator+dt)||
        !std::isfinite(h)||h<VansPhysicsTiming::kMinimumClothFixedTimeStep||h>VansPhysicsTiming::kMaximumClothFixedTimeStep||
        maximumSteps<1||maximumSteps>VansPhysicsTiming::kMaximumSupportedClothSteps)
    {error="Cloth World requires finite time, a supported fixed tick and a bounded catch-up budget";return false;}
    if(inputs.size()!=InstanceCount()){error="Cloth frame must provide exactly one input for each live instance";return false;}
    world.inputIdentities.clear();
    for(const auto& input:inputs)
    {
        const auto* instance=world.Find(input.instance);
        if(!instance){error="Cloth frame contains a stale instance handle";return false;}
        world.inputIdentities.emplace_back(input.instance.index,input.instance.generation);
    }
    std::sort(world.inputIdentities.begin(),world.inputIdentities.end());
    if(std::adjacent_find(world.inputIdentities.begin(),world.inputIdentities.end())!=world.inputIdentities.end())
    {error="Cloth frame contains a duplicate instance handle";return false;}
    world.diagnostics={};world.pendingTicks=0;world.instanceJobs.clear();world.activeWork.clear();
    const double previousFrameTime=world.frameTime;
    world.frameTime+=dt;world.accumulator+=dt;
    const auto requested=std::floor((world.accumulator+1.0e-9)/h);
    world.fixedTimeStep=h;
    if(requested>maximumSteps)
    {
        // 只丢弃超过追赶预算的旧时间；保留形状、速度和固定步余量。
        // 普通慢帧不能触发全体衣物回到 rest pose。
        world.diagnostics.droppedSeconds=(requested-maximumSteps)*h;
        world.accumulator-=world.diagnostics.droppedSeconds;
        world.simulationTime+=world.diagnostics.droppedSeconds;
    }
    const auto compute=GetClothComputeSelection();
    for(const auto& input:inputs)
    {
        auto& instance=*world.Find(input.instance);instance.diagnostics={};
        instance.material.useSimd=instance.collision.useSimd=compute.simd;
        instance.diagnostics.droppedSeconds=world.diagnostics.droppedSeconds;
        std::string inputError;
        if(!ValidateFrameInput(instance,input,inputError))
        {
            instance.registered=false;instance.initialized=false;
            instance.diagnostics.state=VansClothInstanceState::Failed;
            instance.diagnostics.diagnostic=std::move(inputError);
            continue;
        }
        if(!input.enabled||!input.dependenciesAvailable)
        {
            instance.registered=false;instance.initialized=false;
            instance.diagnostics.state=input.dependenciesAvailable?VansClothInstanceState::Disabled:VansClothInstanceState::DependencyUnavailable;
            continue;
        }
        if(!instance.initialized && dt==0)
        {
            // A load/pause presentation is not a simulation starting sample.
            // Start from the final CCT/animation pose of the first advancing
            // frame instead of inventing velocity from a loading pose.
            instance.registered=false;
            if(!instance.everEnabled) BuildRestPositions(instance,input,instance.presentation);
            instance.diagnostics.state=VansClothInstanceState::Ready;
            continue;
        }
        auto reason=VansClothResetReason::None;
        if(!instance.initialized)reason=instance.everEnabled?VansClothResetReason::Enabled:VansClothResetReason::Initialized;
        else if(input.reset)reason=VansClothResetReason::Requested;
        else if(input.spheresWorld.size()!=instance.currentInput.spheresWorld.size()||input.capsuleSpherePairs!=instance.currentInput.capsuleSpherePairs)
            reason=VansClothResetReason::InputChanged;
        else
        {
            const auto& previous=instance.currentInput.rootWorld;
            const float angle=glm::degrees(2.0f*std::acos(glm::clamp(std::abs(glm::dot(Rotation(previous),Rotation(input.rootWorld))),0.0f,1.0f)));
            if(glm::distance(glm::vec3(previous[3]),glm::vec3(input.rootWorld[3]))>instance.settings.teleportDistance||angle>instance.settings.teleportAngleDegrees)
                reason=VansClothResetReason::Teleported;
            for(std::size_t p=0;p<input.pinnedWorld.size() && reason==VansClothResetReason::None;++p)
                if(glm::distance(input.pinnedWorld[p],instance.currentInput.pinnedWorld[p])>instance.settings.teleportDistance)
                    reason=VansClothResetReason::Teleported;
            for(std::size_t s=0;s<input.spheresWorld.size() && reason==VansClothResetReason::None;++s)
                if(glm::distance(glm::vec3(input.spheresWorld[s]),glm::vec3(instance.currentInput.spheresWorld[s]))+
                    std::abs(input.spheresWorld[s].w-instance.currentInput.spheresWorld[s].w)>instance.settings.teleportDistance)
                    reason=VansClothResetReason::Teleported;
        }
        if(reason!=VansClothResetReason::None)
            Reset(instance,input,reason);
        else {std::swap(instance.previousInput,instance.currentInput);instance.currentInput=input;}
        instance.registered=true;instance.diagnostics.state=VansClothInstanceState::Active;
        world.activeWork.push_back(&instance);
    }
    world.framePending=true;
    world.diagnostics.activeInstances=std::uint32_t(world.activeWork.size());
    if(world.activeWork.empty())
    {
        world.accumulator=0;world.simulationTime=world.frameTime;
        world.diagnostics.droppedSeconds=0;
        return true;
    }
    // World 只协调共享固定时钟；独立衣物的整个推进任务并行执行，主线程仅在结果发布前汇合一次。
    const auto ticks=std::uint32_t(std::clamp(std::floor((world.accumulator+1.0e-9)/h),0.0,double(maximumSteps)));
    world.pendingTicks=ticks;
    const float alpha=float(std::clamp((world.accumulator-h*ticks)/h,0.0,1.0));
    {
        // 先提交预估较重的衣物，避免大件衣物排在队尾形成同步长尾。
        std::sort(world.activeWork.begin(),world.activeWork.end(),[](const auto* a,const auto* b)
        {
            const auto cost=[](const auto* i){return i->lastWork?i->lastWork:std::uint64_t(i->mesh->cookParticles.size())*16;};
            return cost(a)>cost(b);
        });
        world.work={ticks,world.simulationTime,previousFrameTime,dt,h,alpha,observer};
        for(auto* instance:world.activeWork)
        {
            world.instanceJobs.emplace_back([instance,work=&world.work]
            {
                if(work->ticks>0)AdvanceInstance(*instance,work->ticks,work->start,work->previousFrameTime,
                    work->dt,work->h,work->observer);
                BuildPresentation(*instance,work->alpha);
            });
        }
        if(world.instanceJobs.size()>1 && Vans::VansJobSystem::Get().IsRunning())
        {
            if(!world.jobs)world.jobs=std::make_shared<Vans::VansJobGroup>(0);
            Vans::VansJobSystem::Get().QueueBorrowedJobGroup(world.instanceJobs,world.jobs);
        }
        else for(auto& job:world.instanceJobs)job();
    }
    return true;
}

bool VansClothWorld::CompleteAdvance(std::string& error)
{
    VANS_ASSERT_MAIN_THREAD();VANS_ASSERT_FRAME_PHASE(VansFramePhase::RenderPrep);
    VANS_PROFILE_SCOPE("Cloth::CompleteAdvance",Vans::ProfileCategory::Physics);
    error.clear();auto& world=*m_Impl;
    if(!world.framePending){error="Cloth frame completion requires a pending frame";return false;}
    if(world.jobs)
    {
        world.jobs->Wait();if(world.jobs->HasErrors())error=world.jobs->GetError();
    }
    world.framePending=false;world.diagnostics.activeInstances=0;
    world.instances.ForEach([&](auto,const std::unique_ptr<Instance>& owned)
    {
        world.diagnostics.activeInstances+=owned->registered?1u:0u;
        world.diagnostics.chunks+=owned->diagnostics.steps;
        // 除粒子预测外，面内和弯曲工作主要随可动面数增长。全固定区域不增加该项。
        if(world.pendingTicks>0)owned->lastWork=std::uint64_t(owned->diagnostics.microsteps)*
            (owned->mesh->cookParticles.size()+2*owned->topology->strains.size());
    });
    if(!error.empty()){world.Fail(error);return false;}
    // 所有任务完成且没有系统性错误后才交换展示缓存。隔离失败的实例保留上一完整帧。
    world.instances.ForEach([](auto,const std::unique_ptr<Instance>& owned)
    {
        if(owned->registered)owned->presentation.swap(owned->pending);
    });
    world.simulationTime+=world.fixedTimeStep*world.pendingTicks;
    world.accumulator=std::max(0.0,world.accumulator-world.fixedTimeStep*world.pendingTicks);
    world.diagnostics.steps=world.pendingTicks;world.diagnostics.accumulatorSeconds=world.accumulator;
    return true;
}

const std::vector<glm::vec3>* VansClothWorld::PresentationPositions(VansClothInstanceHandle handle) const
{if(m_Impl->framePending)return nullptr;const auto* instance=m_Impl->Find(handle);return instance?&instance->presentation:nullptr;}
bool VansClothWorld::HasPendingAdvance() const
{VANS_ASSERT_MAIN_THREAD();return m_Impl->framePending;}
const VansClothDiagnostics* VansClothWorld::Diagnostics(VansClothInstanceHandle handle) const
{if(m_Impl->framePending)return nullptr;const auto* instance=m_Impl->Find(handle);return instance?&instance->diagnostics:nullptr;}
std::optional<float> VansClothWorld::MeasureStretchRatio(VansClothInstanceHandle handle) const
{
    VANS_ASSERT_MAIN_THREAD();
    if(m_Impl->framePending)return std::nullopt;
    const auto* instance=m_Impl->Find(handle);
    if(!instance || !instance->initialized)return std::nullopt;
    VANS_PROFILE_SCOPE("Cloth::MeasureStretch",Vans::ProfileCategory::Physics);
    float ratio=1;
    for(const auto& edge:instance->mesh->dynamicEdges)
        ratio=std::max(ratio,glm::distance(instance->position.Get(edge.a),instance->position.Get(edge.b))/edge.restLength);
    return ratio;
}
const VansClothWorldDiagnostics& VansClothWorld::Diagnostics() const{return m_Impl->diagnostics;}
std::size_t VansClothWorld::InstanceCount() const{return m_Impl->instances.ActiveCount();}
void VansClothWorld::Clear()
{
    VANS_ASSERT_MAIN_THREAD();auto& world=*m_Impl;
    if(world.jobs){world.jobs->Wait();world.jobs.reset();}
    world.framePending=false;world.pendingTicks=0;
    world.instances.Clear();world.topologies.clear();world.diagnostics={};
    world.frameTime=world.simulationTime=world.accumulator=world.fixedTimeStep=0;world.failed=false;
    world.inputIdentities.clear();world.instanceJobs.clear();world.activeWork.clear();
}
}
