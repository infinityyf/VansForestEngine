#include "../VansPhysics.h"
#include "VansClothWorld.h"
#include "../VansClothSystem.h"
#include "../../RuntimeCore/VansGenerationPool.h"
#include "../../RuntimeCore/VansFramePhase.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include "../../Util/VansJobSystem.h"
#include "../../Util/VansFileFingerprint.h"

#include <NvCloth/Cloth.h>
#include <NvCloth/Fabric.h>
#include <NvCloth/Solver.h>
#include <NvClothExt/ClothFabricCooker.h>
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
// Constraint convergence is independent of the Scene fixed tick. NvCloth
// scales the configured material stiffness by its actual iteration dt.
constexpr std::uint32_t MinimumNativeIterationsPerSample=1;
constexpr double MinimumContactForceFrequency=480.0;
constexpr float UnconstrainedMotionRadius=(std::numeric_limits<float>::max)()/65536.f;
constexpr std::uint32_t MaximumIntegrationSteps=128;
// 保持原 128 个外部样本、每样本 4 次迭代的最大原生工作量。
constexpr std::uint32_t MaximumNativeIterationsPerTick=512;
constexpr double MaximumRelativeTravelPerEdge=0.0625;
constexpr double MaximumForceShapeTravelPerEdge=0.25;
constexpr double MaximumSelfCollisionTravelFraction=0.5;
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

struct FabricOwner
{
    nv::cloth::Fabric* fabric=nullptr;
    std::vector<std::int32_t> phaseTypes;
    ~FabricOwner() { if(fabric)fabric->decRefCount(); }
};

struct KinematicSample
{
    glm::mat4 root{1};
    std::vector<glm::vec3> pins;
    std::vector<glm::vec4> spheres;
};

struct Instance
{
    std::shared_ptr<const VansClothPreparedMesh> mesh;
    std::shared_ptr<FabricOwner> fabric;
    nv::cloth::Cloth* cloth=nullptr;
    nv::cloth::Solver* solver=nullptr;
    VansClothSettings settings;
    float initialMassPerArea=0;
    bool registered=false,initialized=false,everEnabled=false;
    VansClothFrameInput previousInput,currentInput;
    std::vector<glm::vec3> previousTick,currentTick,presentation;
    glm::mat4 previousTickRoot{1};
    KinematicSample solved,sampled,integrationStart,integrationTarget;
    glm::dvec3 simulationOrigin{0};
    std::vector<physx::PxVec4> nativeStart,nativeTarget;
    std::vector<glm::vec3> aerodynamicForce, particleVelocity;
    std::vector<float> aerodynamicSlope;
    std::vector<glm::dvec3> predictedTravel;
    VansClothDiagnostics diagnostics;
    std::string backendError;
    std::uint32_t nativeIterationsPerSample=MinimumNativeIterationsPerSample;
    std::uint32_t completedChunks=0;
    std::uint32_t completedNativeIterations=0;
    std::uint64_t lastWork=0;
    ~Instance()
    {
        if(registered && solver)solver->removeCloth(cloth);
        if(cloth)NV_CLOTH_DELETE(cloth);
        delete solver;
    }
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

void EnableInstance(Instance& instance,bool enabled)
{
    if(instance.registered==enabled)return;
    if(enabled)instance.solver->addCloth(instance.cloth);else instance.solver->removeCloth(instance.cloth);
    instance.registered=enabled;
}

void InitializeMotionConstraints(Instance& instance)
{
    instance.cloth->clearMotionConstraints();
    const auto& cloth=*instance.cloth;
    const auto current=cloth.getCurrentParticles();
    auto motion=instance.cloth->getMotionConstraints();
    for(std::size_t p=0;p<current.size();++p)
        motion[p]={current[p].x,current[p].y,current[p].z,
            instance.mesh->initialWorldParticles[p].w==0?0.f:UnconstrainedMotionRadius};
}

void RebaseSimulationOrigin(Instance& instance,const glm::vec3& position)
{
    const auto origin=glm::dvec3(position),delta=origin-instance.simulationOrigin;
    if(glm::length(delta)<=SimulationOriginRebaseDistance)return;
    const auto shift=glm::vec3(delta);
    {
        auto current=instance.cloth->getCurrentParticles();auto previous=instance.cloth->getPreviousParticles();
        for(std::size_t p=0;p<current.size();++p)
        {
            current[p].x-=shift.x;current[p].y-=shift.y;current[p].z-=shift.z;
            previous[p].x-=shift.x;previous[p].y-=shift.y;previous[p].z-=shift.z;
        }
    }
    // Change the native coordinate frame without changing world-space position
    // or particle velocity. Sphere endpoints are republished before simulation.
    instance.cloth->teleport({shift.x,shift.y,shift.z});
    instance.simulationOrigin=origin;
    InitializeMotionConstraints(instance);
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
    const auto particles=static_cast<const nv::cloth::Cloth&>(*instance.cloth).getCurrentParticles();
    for(const auto& p:particles)
    {const glm::vec3 v(p.x,p.y,p.z);volume.minimum=glm::min(volume.minimum,v);maximum=glm::max(maximum,v);}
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

struct VansClothIterationWork { double forceSamples,nativeIterations,convergencePerTick; };
VansClothIterationWork RequiredIterationWork(Instance& instance,float alpha,double h)
{
    VANS_PROFILE_SCOPE("Cloth::IterationBudget",Vans::ProfileCategory::Physics);
    SampleInput(instance,alpha);
    RebaseSimulationOrigin(instance,glm::vec3(instance.sampled.root[3]));
    const auto& cloth=*instance.cloth;
    const auto current=cloth.getCurrentParticles(),previous=cloth.getPreviousParticles();
    const double velocityDt=cloth.getPreviousIterationDt()>0?cloth.getPreviousIterationDt():h;
    const bool moving=instance.sampled.root!=instance.solved.root;
    const auto motion=moving?glm::dmat4(instance.sampled.root)*glm::inverse(glm::dmat4(instance.solved.root)):glm::dmat4(1);
    const auto wind=SampleWindVolume(instance,alpha);
    const auto air=glm::dvec3(wind.mean);
    instance.predictedTravel.assign(current.size(),glm::dvec3(0));
    double particleTravel=0,shapeTravel=0,relativeAirSpeed=0;
    for(std::size_t p=0;p<current.size();++p)
    {
        if(previous[p].w==0)continue;
        const glm::dvec3 local(current[p].x,current[p].y,current[p].z);
        const auto position=local+instance.simulationOrigin;
        const glm::dvec3 velocity=(local-glm::dvec3(previous[p].x,previous[p].y,previous[p].z))/velocityDt;
        const auto frameTravel=moving?glm::dvec3(motion*glm::dvec4(position,1))-position:glm::dvec3(0);
        instance.predictedTravel[p]=velocity*h-frameTravel;
        particleTravel=std::max(particleTravel,glm::length(instance.predictedTravel[p]));
        relativeAirSpeed=std::max({relativeAirSpeed,glm::length(air-velocity),glm::length(air-frameTravel/h)});
    }
    for(std::size_t pin=0;pin<instance.sampled.pins.size();++pin)
    {
        const auto particle=instance.mesh->pinnedParticles[pin];
        const auto& position=current[particle];
        instance.predictedTravel[particle]=glm::dvec3(instance.sampled.pins[pin])-
            glm::dvec3(motion*glm::dvec4(glm::dvec3(position.x,position.y,position.z)+instance.simulationOrigin,1));
        particleTravel=std::max(particleTravel,glm::length(instance.predictedTravel[particle]));
    }
    for(std::size_t s=0;s<instance.sampled.spheres.size();++s)
        shapeTravel=std::max(shapeTravel,glm::distance(glm::dvec3(instance.sampled.spheres[s]),
            glm::dvec3(motion*glm::dvec4(glm::dvec3(instance.solved.spheres[s]),1)))+
            std::abs(double(instance.sampled.spheres[s].w-instance.solved.spheres[s].w)));
    relativeAirSpeed+=wind.variation;
    const double airAcceleration=0.5*1.225/instance.settings.massPerArea*
        (instance.settings.dragCoefficient+instance.settings.liftCoefficient)*relativeAirSpeed*relativeAirSpeed;
    const double gravity=glm::length(glm::dvec3(instance.currentInput.gravityWorld))*std::abs(double(instance.settings.gravityScale));
    const double forceTravel=0.5*(airAcceleration+gravity)*h*h;
    // Constraint convergence depends on relative motion across each dynamic
    // edge. Uniform translation must not be divided by an unrelated tiny edge
    // in a fixed suspension patch. Manual proxy CCD retains its sweep bound.
    const double contactTravel=instance.sampled.spheres.empty()?0:particleTravel+shapeTravel;
    double deformationSteps=0,collisionSteps=0,forceShapeSteps=0,maximumStrain=0;
    for(const auto& edge:instance.mesh->dynamicEdges)
    {
        const double limit=edge.restLength*MaximumRelativeTravelPerEdge;
        const double relativeTravel=glm::length(instance.predictedTravel[edge.a]-instance.predictedTravel[edge.b])+forceTravel;
        deformationSteps=std::max(deformationSteps,relativeTravel/limit);
        forceShapeSteps=std::max(forceShapeSteps,relativeTravel/(edge.restLength*MaximumForceShapeTravelPerEdge));
        const auto& a=current[edge.a];const auto& b=current[edge.b];
        maximumStrain=std::max(maximumStrain,
            glm::length(glm::dvec3(a.x-b.x,a.y-b.y,a.z-b.z))/edge.restLength-1.0);
        if(!instance.sampled.spheres.empty())collisionSteps=std::max(collisionSteps,(contactTravel+forceTravel)/limit);
    }
    double selfCollisionSteps=0;
    if(SelfCollisionDistance(instance)>0 && !instance.mesh->dynamicEdges.empty())
    {
        glm::dvec3 minimum((std::numeric_limits<double>::max)()),maximum(-(std::numeric_limits<double>::max)());
        for(const auto& travel:instance.predictedTravel)
        {minimum=glm::min(minimum,travel);maximum=glm::max(maximum,travel);}
        // The displacement range bounds relative motion of nonadjacent folds.
        // It is translation invariant and uses collision thickness as its scale.
        selfCollisionSteps=(glm::length(maximum-minimum)+2*forceTravel)/
            (SelfCollisionDistance(instance)*MaximumSelfCollisionTravelFraction);
    }
    const auto required=std::ceil(std::max({deformationSteps,collisionSteps,selfCollisionSteps}));
    // 接触会在内部迭代中突变粒子速度；自定义气动力须及时重新取样，不能沿用碰撞前整 tick 的外力。
    const double contactSamples=instance.sampled.spheres.empty()?1.0:std::ceil(h*MinimumContactForceFrequency);
    const auto forceSamples=std::ceil(std::max({forceShapeSteps,collisionSteps,contactSamples}));
    if(!std::isfinite(required)||forceSamples>MaximumIntegrationSteps||required>MaximumNativeIterationsPerTick)
        instance.diagnostics.diagnostic="Cloth integration budget exceeded: required="+std::to_string(required)+
            " particleTravel="+std::to_string(particleTravel)+" proxyTravel="+std::to_string(shapeTravel)+
            " airAcceleration="+std::to_string(airAcceleration)+" previousDt="+std::to_string(velocityDt)+
            " deformationSteps="+std::to_string(deformationSteps)+" collisionSteps="+std::to_string(collisionSteps)+
            " selfCollisionSteps="+std::to_string(selfCollisionSteps);
    // 作者频率给出最低质量预算；较大的边伸长需要额外迭代恢复约束传播。
    // 这里度量几何应变，并不声称它是后端单次投影的数值残差。
    const double convergence=std::ceil(h*instance.settings.convergenceFrequencyHz*std::max(1.0,maximumStrain/ConstraintStrainTarget));
    return {forceSamples,required,convergence};
}

void ApplyNativeSettings(Instance& instance)
{
    const auto& s=instance.settings;
    auto& cloth=*instance.cloth;
    cloth.setStiffnessFrequency(60.0f);
    cloth.setAcceleationFilterWidth(1);
    // The native frame translates the world axes to a nearby origin. Material
    // damping acts on velocity relative to the sampled follow frame.
    cloth.setDamping(physx::PxVec3(0));
    cloth.setFriction(s.friction);
    cloth.setLinearInertia(physx::PxVec3(0));
    cloth.setAngularInertia(physx::PxVec3(0));
    cloth.setCentrifugalInertia(physx::PxVec3(0));
    cloth.enableContinuousCollision(true);
    cloth.setCollisionMassScale(1.0f);
    cloth.setMotionConstraintScaleBias(1,0);
    cloth.setMotionConstraintStiffness(1);
    cloth.setSelfCollisionDistance(SelfCollisionDistance(instance));
    cloth.setSelfCollisionStiffness(s.selfCollisionStiffness);
    std::vector<nv::cloth::PhaseConfig> phases(instance.fabric->phaseTypes.size());
    for(std::size_t i=0;i<phases.size();++i)
    {
        phases[i].mPhaseIndex=std::uint16_t(i);
        const auto type=instance.fabric->phaseTypes[i];
        phases[i].mStiffness=type==nv::cloth::ClothFabricPhaseType::eBENDING?s.bendStiffness:
            type==nv::cloth::ClothFabricPhaseType::eSHEARING?s.shearStiffness:s.stretchStiffness;
    }
    cloth.setPhaseConfig({phases.data(),phases.data()+phases.size()});
}

// Forces use SI area/mass and enter the backend through acceleration, whose
// integrator supplies dt^2. The SDK wind coefficients describe per-iteration
// position corrections and are not the component's physical coefficients.
void PrepareTickParticles(Instance& instance,float windAlpha,float h)
{
    VANS_PROFILE_SCOPE("Cloth::Aerodynamics",Vans::ProfileCategory::Physics);
    // 外力采样步长与约束收敛工作独立；SDK 按此样本分配的迭代数处理内部约束与碰撞。
    instance.cloth->setSolverFrequency(instance.nativeIterationsPerSample/h*
        (1-std::numeric_limits<float>::epsilon()));
    const auto count=instance.mesh->cookParticles.size();
    instance.aerodynamicForce.assign(count,glm::vec3(0));
    instance.aerodynamicSlope.assign(count,0);
    const auto& cloth=*instance.cloth;
    auto current=cloth.getCurrentParticles();
    auto previous=instance.cloth->getPreviousParticles();
    const float nativeDt=instance.cloth->getPreviousIterationDt();
    const float velocityDt=nativeDt>0?nativeDt:h;
    const float retainedVelocity=std::pow(1-instance.settings.damping,60*h);
    const bool moving=instance.sampled.root!=instance.solved.root;
    const auto rootMotion=moving?glm::dmat4(instance.sampled.root)*glm::inverse(glm::dmat4(instance.solved.root)):glm::dmat4(1);
    instance.particleVelocity.resize(count);
    for(std::size_t p=0;p<count;++p)
    {
        const auto position=glm::vec3(current[p].x,current[p].y,current[p].z);
        auto velocity=(position-glm::vec3(previous[p].x,previous[p].y,previous[p].z))/velocityDt;
        if(previous[p].w>0 && instance.settings.damping>0)
        {
            glm::vec3 frameVelocity(0);
            if(moving)
            {
                const auto world=glm::dvec4(glm::dvec3(position)+instance.simulationOrigin,1);
                frameVelocity=glm::vec3((rootMotion*world-world)/double(h));
            }
            velocity=frameVelocity+(velocity-frameVelocity)*retainedVelocity;
            const auto history=position-velocity*velocityDt;
            previous[p].x=history.x;previous[p].y=history.y;previous[p].z=history.z;
        }
        instance.particleVelocity[p]=velocity;
    }
    // 静止零逆质量固定点的两份粒子历史已经精确处于目标位置时，
    // 整张 motion-constraint 表只包含恒等投影；无需让 SDK 每次内部迭代再遍历它。
    // 任一固定点移动、历史尚未收敛或逆质量异常时仍走原来的完整插值约束。
    bool needsMotionConstraints=false;
    for(std::size_t pin=0;pin<instance.sampled.pins.size();++pin)
    {
        const auto p=instance.mesh->pinnedParticles[pin];
        const auto target=glm::vec3(glm::dvec3(instance.sampled.pins[pin])-instance.simulationOrigin);
        // Kinematic pins still contribute their actual surface velocity to
        // triangle airflow, even though their own inverse mass is zero.
        instance.particleVelocity[p]=(target-glm::vec3(current[p].x,current[p].y,current[p].z))/h;
        needsMotionConstraints|=current[p].w!=0 || previous[p].w!=0 ||
            target!=glm::vec3(current[p].x,current[p].y,current[p].z) ||
            target!=glm::vec3(previous[p].x,previous[p].y,previous[p].z);
    }
    if(needsMotionConstraints)
    {
        auto motion=instance.cloth->getMotionConstraints();
        for(std::size_t p=0;p<count;++p)
            motion[p]={current[p].x,current[p].y,current[p].z,UnconstrainedMotionRadius};
        for(std::size_t pin=0;pin<instance.sampled.pins.size();++pin)
        {
            const auto p=instance.mesh->pinnedParticles[pin];
            const auto target=glm::vec3(glm::dvec3(instance.sampled.pins[pin])-instance.simulationOrigin);
            // The backend interpolates zero-radius motion constraints at each
            // internal iteration, just as it interpolates the collision shapes.
            // Jumping both particle histories here moves pins a whole tick early.
            motion[p]={target.x,target.y,target.z,0};
        }
    }
    else if(instance.cloth->getNumMotionConstraints()!=0)
        instance.cloth->clearMotionConstraints();
    const auto& triangles=instance.mesh->particleTriangles;
    // 八个相关天气场样本在衣物表面插值，避免逐三角形重复计算 Fourier 模态。
    // 物理子样本在相邻天气快照之间连续采样，不另设 Cloth 风源或随机抖动。
    const auto wind=SampleWindVolume(instance,windAlpha);
    for(std::size_t t=0;t<triangles.size();t+=3)
    {
        const auto a=triangles[t],b=triangles[t+1],c=triangles[t+2];
        const auto position=[&](std::uint32_t p){return glm::vec3(current[p].x,current[p].y,current[p].z);};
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
        const float areaScale=instance.mesh->aerodynamicAreaScale.empty()?1.f:instance.mesh->aerodynamicAreaScale[t/3];
        const float densityArea=0.25f*1.225f*doubleArea*areaScale;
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
    auto accelerations=instance.cloth->getParticleAccelerations();
    for(std::size_t p=0;p<count;++p)
    {
        const float inverse=previous[p].w;
        const auto acceleration=instance.aerodynamicForce[p]*(inverse/(1+h*inverse*instance.aerodynamicSlope[p]));
        accelerations[p]={acceleration.x,acceleration.y,acceleration.z,0};
    }
}

void ReadPositions(Instance& instance,std::vector<glm::vec3>& positions)
{
    const auto& cloth=*instance.cloth;
    auto mapped=cloth.getCurrentParticles();
    positions.resize(mapped.size());
    for(std::size_t i=0;i<positions.size();++i)
        positions[i]=glm::vec3(glm::dvec3(mapped[i].x,mapped[i].y,mapped[i].z)+instance.simulationOrigin);
}

void SetShapes(Instance& instance,const std::vector<glm::vec4>& start,const std::vector<glm::vec4>& target)
{
    instance.nativeStart.resize(start.size());instance.nativeTarget.resize(target.size());
    for(std::size_t sphere=0;sphere<start.size();++sphere)
    {
        const auto& a=start[sphere];const auto& b=target[sphere];
        const auto localA=glm::vec3(glm::dvec3(a)-instance.simulationOrigin),localB=glm::vec3(glm::dvec3(b)-instance.simulationOrigin);
        instance.nativeStart[sphere]={localA.x,localA.y,localA.z,a.w+ContactThickness(instance)};
        instance.nativeTarget[sphere]={localB.x,localB.y,localB.z,b.w+ContactThickness(instance)};
    }
    if(start.empty())instance.cloth->setSpheres({},{});
    else instance.cloth->setSpheres({instance.nativeStart.data(),instance.nativeStart.data()+instance.nativeStart.size()},
        {instance.nativeTarget.data(),instance.nativeTarget.data()+instance.nativeTarget.size()});
}

void SetCapsules(Instance& instance,const std::vector<std::uint32_t>& pairs)
{
    if(pairs.empty())instance.cloth->setCapsules({},0,instance.cloth->getNumCapsules());
    else instance.cloth->setCapsules({pairs.data(),pairs.data()+pairs.size()},0,instance.cloth->getNumCapsules());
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

// 仅作用于表现输出/初始化，不把视觉修正反馈到积分历史。
void ProjectContacts(Instance& instance,const VansClothFrameInput& input,std::vector<glm::vec3>& positions,bool presentation)
{
    if(input.spheresWorld.empty() && input.capsuleSpherePairs.empty())return;
    const auto project=[&](glm::vec3& point,const glm::vec3& center,float radius)
    {
        const auto delta=point-center;const float distance=glm::length(delta);
        if(distance>=radius)return;
        const auto before=point;
        point=center+(distance>1.0e-8f?delta/distance:glm::vec3(0,0,1))*radius;
        ++instance.diagnostics.contacts;
        if(presentation)
        {
            ++instance.diagnostics.presentationCorrections;
            instance.diagnostics.maximumPresentationCorrection=std::max(instance.diagnostics.maximumPresentationCorrection,glm::distance(before,point));
        }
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
    ProjectContacts(instance,input,positions,false);
}

void Reset(Instance& instance,const VansClothFrameInput& input,VansClothResetReason reason)
{
    BuildRestPositions(instance,input,instance.currentTick);
    instance.simulationOrigin=glm::dvec3(input.rootWorld[3]);
    instance.cloth->setTranslation({float(instance.simulationOrigin.x),float(instance.simulationOrigin.y),float(instance.simulationOrigin.z)});
    {
        auto current=instance.cloth->getCurrentParticles();auto previous=instance.cloth->getPreviousParticles();
        for(std::size_t p=0;p<instance.currentTick.size();++p)
        {
            const auto position=glm::vec3(glm::dvec3(instance.currentTick[p])-instance.simulationOrigin);
            const float inverseMass=float(double(instance.mesh->initialWorldParticles[p].w)*instance.initialMassPerArea/instance.settings.massPerArea);
            current[p]=previous[p]=physx::PxVec4(position.x,position.y,position.z,inverseMass);
        }
    }
    instance.previousTick=instance.currentTick;instance.presentation=instance.currentTick;
    instance.previousTickRoot=input.rootWorld;
    instance.solved={input.rootWorld,input.pinnedWorld,input.spheresWorld};
    instance.previousInput=instance.currentInput=input;
    SetShapes(instance,input.spheresWorld,input.spheresWorld);
    SetCapsules(instance,input.capsuleSpherePairs);
    InitializeMotionConstraints(instance);
    instance.cloth->clearInterpolation();instance.cloth->clearInertia();instance.cloth->wakeUp();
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

void AdvanceInstance(Instance& instance,std::uint32_t ticks,double simulationStart,
    double previousFrameTime,double frameDelta,double h)
{
    VANS_PROFILE_SCOPE("Cloth::AdvanceInstance",Vans::ProfileCategory::Physics);
    // 每个固定 tick 至少采样一次外力，快速形变、接触和自碰撞仍由相对运动界限提高采样。
    // SDK 内部迭代预算独立保留，不能将外部力采样频率再当作约束精度下限。
    for(std::uint32_t tick=0;tick<ticks;++tick)
    {
        const double tickStart=simulationStart+h*tick,tickTime=tickStart+h;
        const float endAlpha=frameDelta>0?float(std::clamp((tickTime-previousFrameTime)/frameDelta,0.0,1.0)):1.0f;
        const auto work=RequiredIterationWork(instance,endAlpha,h);
        const double required=work.nativeIterations;
        if(!std::isfinite(required)||!std::isfinite(work.forceSamples)||work.forceSamples>MaximumIntegrationSteps||required>MaximumNativeIterationsPerTick)
        {
            EnableInstance(instance,false);instance.initialized=false;
            instance.diagnostics.state=VansClothInstanceState::Failed;return;
        }
        const auto integrationSteps=std::max(1u,std::uint32_t(work.forceSamples));
        const double integrationStep=h/integrationSteps;
        const auto precisionIterations=std::max(MinimumNativeIterationsPerSample,
            std::uint32_t(std::ceil(required/integrationSteps)));
        if(precisionIterations*integrationSteps>MaximumNativeIterationsPerTick)
        {
            instance.diagnostics.diagnostic="Cloth native iteration budget exceeded after sample rounding";
            EnableInstance(instance,false);instance.initialized=false;
            instance.diagnostics.state=VansClothInstanceState::Failed;return;
        }
        instance.nativeIterationsPerSample=std::max(precisionIterations,
            std::min(std::uint32_t(std::ceil(work.convergencePerTick/integrationSteps)),MaximumNativeIterationsPerTick/integrationSteps));
        instance.previousTick.swap(instance.currentTick);
        instance.previousTickRoot=instance.solved.root;
        instance.integrationStart=instance.solved;instance.integrationTarget=instance.sampled;
        for(std::uint32_t integration=0;integration<integrationSteps;++integration)
        {
            const double sampleTime=tickStart+integrationStep*(integration+1);
            const float alpha=frameDelta>0?float(std::clamp((sampleTime-previousFrameTime)/frameDelta,0.0,1.0)):1.0f;
            const auto& a=instance.previousInput;const auto& b=instance.currentInput;
            const auto& start=instance.integrationStart;const auto& target=instance.integrationTarget;
            InterpolateKinematics(start.root,start.pins,start.spheres,target.root,target.pins,target.spheres,
                float(integration+1)/integrationSteps,instance.sampled);
            SetShapes(instance,instance.solved.spheres,instance.sampled.spheres);
            const auto gravity=glm::mix(a.gravityWorld,b.gravityWorld,alpha)*instance.settings.gravityScale;
            if(a.wind.direction!=b.wind.direction || a.wind.speedMetersPerSecond!=b.wind.speedMetersPerSecond ||
                (b.wind.turbulenceIntensity>0 && b.wind.speedMetersPerSecond>0))instance.cloth->wakeUp();
            instance.cloth->setGravity({gravity.x,gravity.y,gravity.z});
            PrepareTickParticles(instance,alpha,float(integrationStep));
            {
                VANS_PROFILE_SCOPE("Cloth::NativeSolve",Vans::ProfileCategory::Physics);
                if(instance.solver->beginSimulation(float(integrationStep)))
                {
                    const auto chunks=instance.solver->getSimulationChunkCount();
                    try {for(int chunk=0;chunk<chunks;++chunk)instance.solver->simulateChunk(chunk);}
                    catch(...) {instance.solver->endSimulation();throw;}
                    instance.solver->endSimulation();instance.completedChunks+=std::uint32_t(chunks);
                    instance.diagnostics.nativeIterations+=instance.nativeIterationsPerSample;
                    if(instance.solver->hasError())
                    {instance.backendError="NvCloth instance solver reported an unrecoverable error";return;}
                }
            }
            instance.completedNativeIterations+=instance.nativeIterationsPerSample;
            const auto particles=static_cast<const nv::cloth::Cloth&>(*instance.cloth).getCurrentParticles();
            for(std::size_t p=0;p<particles.size();++p)
                if(!Finite(glm::vec3(particles[p].x,particles[p].y,particles[p].z)))
            {instance.backendError="Cloth particle "+std::to_string(p)+" became nonfinite";return;}
            instance.solved=instance.sampled;++instance.diagnostics.substeps;
        }
        // Intermediate force samples consume native particles directly. Only
        // the completed fixed tick needs an owned world-space presentation.
        ReadPositions(instance,instance.currentTick);
        for(std::size_t p=0;p<instance.currentTick.size();++p)if(!Finite(instance.currentTick[p]))
        {instance.backendError="Cloth particle "+std::to_string(p)+" became nonfinite";return;}
        ++instance.diagnostics.steps;
    }
}
void BuildPresentation(Instance& instance,float alpha)
{
    if(!instance.registered)return;
    const bool sameRoot=instance.currentInput.rootWorld==instance.previousTickRoot &&
        instance.currentInput.rootWorld==instance.solved.root;
    VANS_PROFILE_SCOPE(sameRoot?"Cloth::PresentationStaticRoot":"Cloth::PresentationRootMotion",Vans::ProfileCategory::Physics);
    instance.presentation.resize(instance.currentTick.size());
    if(sameRoot)
    {
        // 同一参考帧无须逐粒子往返变换；双精度插值避免大世界坐标的额外舍入损失。
        for(std::size_t p=0;p<instance.presentation.size();++p)
            instance.presentation[p]=glm::vec3(glm::mix(glm::dvec3(instance.previousTick[p]),
                glm::dvec3(instance.currentTick[p]),double(alpha)));
    }
    else
    {
        const auto inversePrevious=glm::inverse(instance.previousTickRoot),inverseCurrent=glm::inverse(instance.solved.root);
        for(std::size_t p=0;p<instance.presentation.size();++p)
        {
            const auto a=inversePrevious*glm::vec4(instance.previousTick[p],1),b=inverseCurrent*glm::vec4(instance.currentTick[p],1);
            instance.presentation[p]=glm::vec3(instance.currentInput.rootWorld*glm::mix(a,b,alpha));
        }
    }
    for(std::size_t pin=0;pin<instance.mesh->pinnedParticles.size();++pin)
        instance.presentation[instance.mesh->pinnedParticles[pin]]=instance.currentInput.pinnedWorld[pin];
    ProjectContacts(instance,instance.currentInput,instance.presentation,true);
}

}

struct VansClothWorld::Impl
{
    Vans::VansGenerationPool<std::unique_ptr<Instance>> instances;
    std::map<std::uint64_t,std::shared_ptr<FabricOwner>> fabrics;
    VansClothWorldDiagnostics diagnostics;
    double frameTime=0,simulationTime=0,accumulator=0;
    double fixedTimeStep=0;
    std::vector<std::pair<std::uint32_t,std::uint32_t>> inputIdentities;
    std::vector<Vans::VansJobSystem::Job> instanceJobs;
    std::vector<Instance*> activeWork;
    bool failed=false,framePending=false;
    std::uint32_t pendingTicks=0;
    std::shared_ptr<Vans::VansJobGroup> jobs;

    Instance* Find(VansClothInstanceHandle handle)
    {auto* slot=instances.Resolve(handle);return slot?slot->get():nullptr;}

    void Enable(Instance& instance,bool enabled)
    {
        EnableInstance(instance,enabled);
    }
    void Fail(const std::string& error)
    {
        failed=true;
        instances.ForEach([&](auto,const std::unique_ptr<Instance>& instance)
        {
            Enable(*instance,false);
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
    auto* factory=VansClothSystem::GetInstance().GetFactory();
    if(!factory){error="Cloth CPU factory is not initialized";return {};}
    auto key=Vans::ContinueMemoryFnv1a64(Vans::VANS_FNV1A64_OFFSET_BASIS,mesh->geometryFingerprint.data(),mesh->geometryFingerprint.size());
    key=Vans::ContinueMemoryFnv1a64(key,&mesh->initialScale,sizeof(mesh->initialScale));
    key=Vans::ContinueMemoryFnv1a64(key,mesh->pinnedParticles.data(),mesh->pinnedParticles.size()*sizeof(std::uint32_t));
    key=Vans::ContinueMemoryFnv1a64(key,mesh->originalToParticle.data(),mesh->originalToParticle.size()*sizeof(std::uint32_t));
    key=Vans::ContinueMemoryFnv1a64(key,mesh->particleTriangles.data(),mesh->particleTriangles.size()*sizeof(std::uint32_t));
    std::shared_ptr<FabricOwner> fabric;
    if(const auto found=m_Impl->fabrics.find(key);found!=m_Impl->fabrics.end())fabric=found->second;
    else
    {
        fabric=std::make_shared<FabricOwner>();
        std::vector<physx::PxVec4> particles;std::vector<float> inverseMasses;
        for(const auto& p:mesh->cookParticles){particles.emplace_back(p.x,p.y,p.z,p.w);inverseMasses.push_back(p.w);}
        nv::cloth::ClothMeshDesc descriptor;
        descriptor.points.data=particles.data();descriptor.points.count=std::uint32_t(particles.size());descriptor.points.stride=sizeof(physx::PxVec4);
        descriptor.invMasses.data=inverseMasses.data();descriptor.invMasses.count=std::uint32_t(inverseMasses.size());descriptor.invMasses.stride=sizeof(float);
        descriptor.triangles.data=mesh->particleTriangles.data();descriptor.triangles.count=std::uint32_t(mesh->particleTriangles.size()/3);descriptor.triangles.stride=3*sizeof(std::uint32_t);
        nv::cloth::Vector<std::int32_t>::Type phaseTypes;
        fabric->fabric=NvClothCookFabricFromMesh(factory,descriptor,physx::PxVec3(0,-1,0),&phaseTypes,true);
        if(!fabric->fabric){error="Cloth Fabric cooking failed";return {};}
        fabric->phaseTypes.assign(phaseTypes.begin(),phaseTypes.end());
        m_Impl->fabrics.emplace(key,fabric);
    }
    auto instance=std::make_unique<Instance>();instance->mesh=std::move(mesh);instance->fabric=std::move(fabric);
    instance->solver=factory->createSolver();
    if(!instance->solver){error="Cloth instance solver creation failed";return {};}
    instance->settings=settings;instance->initialMassPerArea=instance->mesh->massPerArea;
    std::vector<physx::PxVec4> particles;
    for(const auto& p:instance->mesh->cookParticles)
    {
        const double inverseMass=double(p.w)*instance->initialMassPerArea/settings.massPerArea;
        if(!std::isfinite(inverseMass)||inverseMass>(std::numeric_limits<float>::max)()||
            (inverseMass>0 && inverseMass<(std::numeric_limits<float>::min)()))
        {error="Cloth massPerArea exceeds the prepared mesh's supported inverse-mass range";return {};}
        particles.emplace_back(p.x,p.y,p.z,float(inverseMass));
    }
    instance->cloth=factory->createCloth({particles.data(),particles.data()+particles.size()},*instance->fabric->fabric);
    if(!instance->cloth){error="Cloth native instance creation failed";return {};}
    ApplyNativeSettings(*instance);
    instance->cloth->setRestPositions({particles.data(),particles.data()+particles.size()});
    const auto& samples=instance->mesh->virtualParticles;
    if(!samples.empty())
    {
        const auto* begin=reinterpret_cast<const std::uint32_t(*)[4]>(samples.data());
        std::array<physx::PxVec3,4> weights;
        for(std::size_t i=0;i<weights.size();++i){const auto w=instance->mesh->virtualWeights[i];weights[i]={w.x,w.y,w.z};}
        instance->cloth->setVirtualParticles({begin,begin+samples.size()},{weights.data(),weights.data()+weights.size()});
    }
    for(const auto& p:instance->mesh->initialWorldParticles)instance->presentation.emplace_back(p.x,p.y,p.z);
    return m_Impl->instances.Emplace(std::move(instance));
}

bool VansClothWorld::Destroy(VansClothInstanceHandle handle)
{
    VANS_ASSERT_MAIN_THREAD();if(m_Impl->framePending)return false;
    auto* instance=m_Impl->Find(handle);if(!instance)return false;
    m_Impl->Enable(*instance,false);
    if(!m_Impl->instances.Release(handle)) return false;
    for(auto it=m_Impl->fabrics.begin();it!=m_Impl->fabrics.end();)
        if(it->second.use_count()==1) it=m_Impl->fabrics.erase(it);else ++it;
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
    for(const auto& particle:instance->mesh->initialWorldParticles)
    {
        const double inverseMass=double(particle.w)*instance->initialMassPerArea/settings.massPerArea;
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
        auto current=instance->cloth->getCurrentParticles();auto previous=instance->cloth->getPreviousParticles();
        for(std::uint32_t p=0;p<current.size();++p)
            current[p].w=previous[p].w=float(double(instance->mesh->initialWorldParticles[p].w)*instance->initialMassPerArea/settings.massPerArea);
    }
    instance->settings=settings;ApplyNativeSettings(*instance);instance->cloth->wakeUp();return true;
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
    const std::vector<VansClothFrameInput>& inputs,std::string& error)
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
    world.diagnostics={};world.pendingTicks=0;world.jobs.reset();world.instanceJobs.clear();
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
    for(const auto& input:inputs)
    {
        auto& instance=*world.Find(input.instance);instance.diagnostics={};
        instance.diagnostics.droppedSeconds=world.diagnostics.droppedSeconds;
        instance.backendError.clear();instance.completedChunks=instance.completedNativeIterations=0;
        std::string inputError;
        if(!ValidateFrameInput(instance,input,inputError))
        {
            world.Enable(instance,false);instance.initialized=false;
            instance.diagnostics.state=VansClothInstanceState::Failed;
            instance.diagnostics.diagnostic=std::move(inputError);
            continue;
        }
        if(!input.enabled||!input.dependenciesAvailable)
        {
            world.Enable(instance,false);instance.initialized=false;
            instance.diagnostics.state=input.dependenciesAvailable?VansClothInstanceState::Disabled:VansClothInstanceState::DependencyUnavailable;
            continue;
        }
        if(!instance.initialized && dt==0)
        {
            // A load/pause presentation is not a simulation starting sample.
            // Start from the final CCT/animation pose of the first advancing
            // frame instead of inventing velocity from a loading pose.
            world.Enable(instance,false);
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
        world.Enable(instance,true);instance.diagnostics.state=VansClothInstanceState::Active;
        ++world.diagnostics.activeInstances;
    }
    world.framePending=true;
    if(world.diagnostics.activeInstances==0)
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
        world.activeWork.clear();
        world.instances.ForEach([&](auto,const std::unique_ptr<Instance>& owned)
        {if(owned->registered)world.activeWork.push_back(owned.get());});
        // 先提交预估较重的衣物，避免大件衣物排在队尾形成同步长尾。
        std::stable_sort(world.activeWork.begin(),world.activeWork.end(),[](const auto* a,const auto* b)
        {
            const auto cost=[](const auto* i){return i->lastWork?i->lastWork:std::uint64_t(i->mesh->cookParticles.size())*16;};
            return cost(a)>cost(b);
        });
        for(auto* instance:world.activeWork)
        {
            world.instanceJobs.emplace_back([instance,ticks,start=world.simulationTime,previousFrameTime,dt,h,alpha]
            {
                if(ticks>0)AdvanceInstance(*instance,ticks,start,previousFrameTime,dt,h);
                if(instance->backendError.empty())BuildPresentation(*instance,alpha);
            });
        }
        if(world.instanceJobs.size()>1 && Vans::VansJobSystem::Get().IsRunning())
        {
            world.jobs=Vans::VansJobSystem::Get().QueueJobGroup(world.instanceJobs);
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
        world.jobs.reset();
    }
    world.framePending=false;world.diagnostics.activeInstances=0;
    world.instances.ForEach([&](auto,const std::unique_ptr<Instance>& owned)
    {
        world.diagnostics.activeInstances+=owned->registered?1u:0u;
        world.diagnostics.chunks+=owned->completedChunks;
        if(world.pendingTicks>0)owned->lastWork=std::uint64_t(owned->completedNativeIterations)*owned->mesh->cookParticles.size();
        if(error.empty() && !owned->backendError.empty())error=owned->backendError;
    });
    if(!error.empty()){world.Fail(error);return false;}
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
        ratio=std::max(ratio,glm::distance(instance->currentTick[edge.a],instance->currentTick[edge.b])/edge.restLength);
    return ratio;
}
const VansClothWorldDiagnostics& VansClothWorld::Diagnostics() const{return m_Impl->diagnostics;}
std::size_t VansClothWorld::InstanceCount() const
{std::size_t count=0;m_Impl->instances.ForEach([&](auto,const auto&){++count;});return count;}
void VansClothWorld::Clear()
{
    VANS_ASSERT_MAIN_THREAD();auto& world=*m_Impl;
    if(world.jobs){world.jobs->Wait();world.jobs.reset();}
    world.framePending=false;world.pendingTicks=0;
    world.instances.ForEach([&](auto,const std::unique_ptr<Instance>& instance){world.Enable(*instance,false);});
    world.instances.Clear();world.fabrics.clear();world.diagnostics={};
    world.frameTime=world.simulationTime=world.accumulator=world.fixedTimeStep=0;world.failed=false;
    world.inputIdentities.clear();world.instanceJobs.clear();world.activeWork.clear();
}
}
