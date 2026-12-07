#include "HairPhysicsContractTests.h"
#include "../EngineCore/PhysicsCore/Hair/VansHairSimulation.h"
#include "../EngineCore/PhysicsCore/Hair/VansHairGuideBinding.h"
#include "../EngineCore/PhysicsCore/VansSecondaryMotionCollisions.h"
#include "../EngineCore/SceneCore/VansSceneHairPhysicsConfig.h"
#include "../EngineCore/WeatherCore/VansWind.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueAccess.h"
#include "../EngineCore/AssetCore/Serialization/VansSerializedValueJsonAdapter.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>
#include <fstream>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <array>
#include <chrono>
#include <filesystem>
#include <memory>

namespace
{
void Require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}
Vans::VansHairGuide Guide()
{
    Vans::VansHairGuide result;
    for (int i = 0; i < 8; ++i) result.points.emplace_back(i * 0.025f, 0.0f, 0.0f);
    return result;
}
Vans::VansWindSample UniformWind(const glm::vec3& velocity)
{
    Vans::VansWindSample sample;
    sample.speedMetersPerSecond=glm::length(velocity);
    if(sample.speedMetersPerSecond>0)sample.direction={velocity.x/sample.speedMetersPerSecond,
        velocity.y/sample.speedMetersPerSecond,velocity.z/sample.speedMetersPerSecond};
    return sample;
}
Vans::VansHairSimulation Make(Vans::VansHairSimulationSettings settings = {})
{
    Vans::VansHairSimulation simulation;
    std::string error;
    Require(simulation.Initialize({Guide()}, settings, error), error.c_str());
    Require(simulation.Advance(0.0f, {glm::mat4(1)}, {}, {}, true, error), error.c_str());
    return simulation;
}
void Advance(Vans::VansHairSimulation& simulation, float dt, const glm::mat4& transform = glm::mat4(1),
    const std::vector<Vans::VansHairCollisionCapsule>& colliders = {},
    const glm::vec3& airVelocityMetersPerSecond = glm::vec3(0))
{
    std::string error;
    Require(simulation.Advance(dt, {transform}, colliders, UniformWind(airVelocityMetersPerSecond), false, error), error.c_str());
}

void TestHairReinitialization()
{
    auto reused = Make();
    for (int i = 0; i < 12; ++i) Advance(reused, 1.f / 60);
    std::vector<Vans::VansHairGuide> guides{Guide(), Guide()};
    guides[0].points.resize(5);
    for (auto& p : guides[1].points) p = glm::vec3(.03f, -p.x, .02f);
    Vans::VansHairSimulationSettings settings;
    settings.shapeCompliance = .001f;
    settings.maximumSteps = 4;
    settings.rootAttachmentFalloff = .6f;
    Vans::VansHairSimulation fresh;
    std::string error;
    Require(reused.Initialize(guides, settings, error) && fresh.Initialize(guides, settings, error), error.c_str());
    for (int frame = 0; frame < 60; ++frame)
    {
        const float time = frame / 60.f;
        const auto pose = glm::translate(glm::mat4(1), glm::vec3(.01f * std::sin(time), .01f * time, 0));
        std::vector<Vans::VansHairCollisionCapsule> colliders;
        if (frame % 3 != 0) colliders.push_back({{.1f,-.06f,0},{.1f,-.09f,0},
            {.099f,-.06f,0},{.099f,-.09f,0},.01f});
        const float dt = frame % 4 == 0 ? 1.f / 30 : 1.f / 144;
        for (auto* simulation : {&reused, &fresh})
            Require(simulation->Advance(dt, {pose,pose}, colliders, UniformWind({0,0,2}), false, error), error.c_str());
        Require(reused.Positions() == fresh.Positions() && reused.SegmentTransforms() == fresh.SegmentTransforms(),
            "Reinitialization retained geometry, compliance or substep data from the previous binding");
    }
    std::cout << "HAIR_REINITIALIZATION_PASS topology=settings=collider_count=variable_steps\n";
}

void TestRecordedHairContact()
{
    // A real first movement tick with the original, softer style parameter.
    // This isolates the contact length fix from the production style retune.
    std::ifstream stream(std::filesystem::path(__FILE__).parent_path()/"Fixtures/Hair/MovementContactFirstStep.json");
    Require(bool(stream),"Recorded Hair contact fixture is unavailable");
    const auto fixture=nlohmann::json::parse(stream);
    Vans::VansSceneHairPhysicsConfig config;
    std::string error;
    Require(Vans::VansReadHairPhysicsData(Vans::DecodeSerializedValueJson(fixture.at("author_data")),config,error),error.c_str());
    const float scale=fixture.at("mesh_scale");
    for(auto& guide:config.guides)for(auto& p:guide.points)p*=scale;
    for(auto& region:config.attachments){region.center*=scale;region.cardAnchor*=scale;region.radius*=scale;region.falloff*=scale;}
    Vans::VansHairSimulation simulation;
    Require(simulation.Initialize(config.guides,config.simulation,error,config.attachments),error.c_str());
    const auto vec=[](const nlohmann::json& v){return glm::vec3(v.at(0).get<float>(),v.at(1).get<float>(),v.at(2).get<float>());};
    for(const auto& input:fixture.at("inputs"))
    {
        std::vector<glm::mat4> attachments;
        for(const auto& value:input.at("attachments"))
        {
            glm::mat4 matrix(1);
            for(int c=0;c<4;++c)for(int r=0;r<4;++r)matrix[c][r]=value.at(c*4+r).get<float>();
            attachments.push_back(matrix);
        }
        std::vector<Vans::VansHairCollisionCapsule> capsules;
        for(const auto& value:input.at("capsules"))capsules.push_back({vec(value.at("a")),vec(value.at("b")),
            vec(value.at("previous_a")),vec(value.at("previous_b")),value.at("radius").get<float>()});
        const auto& w=input.at("wind");
        Vans::VansWindSample wind;
        wind.direction=w.at("direction").get<std::array<float,3>>();wind.speedMetersPerSecond=w.at("speed");
        wind.timeSeconds=w.at("time");wind.turbulenceIntensity=w.at("turbulence");
        wind.turbulenceLengthMeters=w.at("length");wind.advectionMeters=w.at("advection").get<std::array<double,3>>();
        Require(simulation.Advance(input.at("dt"),attachments,capsules,wind,input.at("reset"),error),error.c_str());
        for(unsigned p=0;p<3;++p)
            Require(glm::length(simulation.Positions()[p]-glm::vec3(attachments.front()*glm::vec4(config.guides.front().points[p],1)))<1.e-6f,
                "Recorded contact moved an authored fixed attachment");
    }
    Require(simulation.Diagnostics().maximumStretchRatio<1.15f,"Recorded body contact undid the coarse guide length bound");
    Require(simulation.Diagnostics().contacts>0,"Recorded movement did not exercise contact");
    const auto& final=fixture.at("inputs").back();
    for(const auto& cap:final.at("capsules"))if(cap.at("id")==19)
    {
        const auto center=vec(cap.at("b"));
        const auto a=simulation.Positions()[6],edge=simulation.Positions()[7]-a;
        const float t=glm::clamp(glm::dot(center-a,edge)/glm::dot(edge,edge),0.f,1.f);
        Require(glm::length(a+t*edge-center)+.00001f>=cap.at("radius").get<float>()+config.simulation.particleRadius,
            "Recorded neck contact was traded for guide penetration");
    }
    std::cout<<"HAIR_RECORDED_CONTACT_PASS stretch="<<simulation.Diagnostics().maximumStretchRatio<<'\n';
}

void TestHairPrecisionBudgets()
{
    // 高精度参考保留原来的 2% 合同，不再把它误用到低频 production 设置。
    Vans::VansHairSimulationSettings referenceSettings;
    referenceSettings.fixedStep=1.f/240;
    referenceSettings.maximumSteps=16;
    referenceSettings.iterations=6;
    auto reference=Make(referenceSettings);
    for(unsigned frame=0;frame<240;++frame)Advance(reference,referenceSettings.fixedStep);
    Require(reference.Diagnostics().maximumStretchRatio<1.02f,
        "240 Hz / 6 iteration reference exceeded the 2 percent precision budget");
    std::cout<<"[HairPrecisionReference] hz=240 iterations=6 stretch="
        <<reference.Diagnostics().maximumStretchRatio<<'\n';

    const Vans::VansHairSimulationSettings productionSettings;
    Require(productionSettings.fixedStep==1.f/60 && productionSettings.iterations==2 &&
        productionSettings.maximumSteps==4,"Production stability contract stopped exercising the low-cost default");
    const auto rest=Guide();
    float restLength=0;
    for(std::size_t i=1;i<rest.points.size();++i)restLength+=glm::length(rest.points[i]-rest.points[i-1]);
    constexpr float stretchBudget=1.10f;
    const float reachBudget=restLength*stretchBudget+.0001f;
    // 无风、固定根重力测试中，动能不能无界超过发束可下降高度的势能。
    // 四倍离散误差余量检测能量爆炸，形变误差另由逐段 10% 上限约束。
    const float energyBudget=4*glm::length(productionSettings.gravity)*reachBudget*float(rest.points.size());
    for(const float fps:{30.f,60.f,120.f,14.f,10.f})
    {
        auto production=Make();
        auto previous=production.Positions();
        float maximumStretch=1,maximumEnergy=0;
        const float dt=1/fps;
        for(unsigned frame=0;frame<unsigned(3*fps);++frame)
        {
            Advance(production,dt);
            const auto& diagnostic=production.Diagnostics();
            Require(!diagnostic.reset && diagnostic.droppedSeconds==0 &&
                diagnostic.steps<=productionSettings.maximumSteps,
                "Production hair exceeded its bounded continuous catch-up budget");
            Require(std::isfinite(diagnostic.maximumStretchRatio) && diagnostic.maximumStretchRatio<stretchBudget,
                "60 Hz / 2 iteration production hair exceeded the 10 percent stability budget");
            maximumStretch=std::max(maximumStretch,diagnostic.maximumStretchRatio);
            const auto& positions=production.Positions();
            float kineticEnergy=0;
            for(std::size_t particle=0;particle<positions.size();++particle)
            {
                const auto& point=positions[particle];
                Require(std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) &&
                    glm::length(point-rest.points.front())<=reachBudget,
                    "Production hair produced non-finite or unbounded positions");
                const auto velocity=(point-previous[particle])/dt;
                kineticEnergy+=.5f*glm::dot(velocity,velocity);
            }
            Require(std::isfinite(kineticEnergy) && kineticEnergy<energyBudget,
                "Production hair exceeded its bounded gravity energy envelope");
            maximumEnergy=std::max(maximumEnergy,kineticEnergy);
            for(const auto& transform:production.SegmentTransforms())
                for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)
                    Require(std::isfinite(transform[column][row]),"Production hair published a non-finite skin matrix");
            Require(glm::length(positions[0]-rest.points[0])<1.e-6f &&
                glm::length(positions[1]-rest.points[1])<1.e-6f,
                "Production precision budget weakened the fixed root or root tangent");
            previous=positions;
        }
        const auto paused=production.Positions();
        Advance(production,0);
        Require(production.Positions()==paused,"Production stability sequence advanced during pause");
        std::cout<<"[HairProductionStability] hz=60 iterations=2 fps="<<fps
            <<" maximumStretch="<<maximumStretch<<" maximumEnergy="<<maximumEnergy
            <<" energyBudget="<<energyBudget<<'\n';
    }
    std::cout<<"HAIR_PRECISION_BUDGET_PASS reference_2_percent=240Hz_6iter "
        "production_10_percent=60Hz_2iter finite=pass energy=bounded fixed_roots=pass pause=pass\n";
}

void TestHairAerodynamics()
{
    using namespace Vans;
    const glm::vec3 tangent(1,0,0),boost(2,-3,4);
    for(float dt:{.001f,1.f/240,1.f/60,.2f})for(float drag:{0.f,.5f,1000.f,std::numeric_limits<float>::max()})for(float speed:{0.f,1.f,8.f,100.f})
    {
        const glm::vec3 velocity(1,2,-1),air(3,0,speed);
        const auto next=AdvanceHairAirDrag(velocity,air,tangent,drag,dt);
        const auto relative=air-velocity,after=air-next;
        Require(glm::dot(after,after)<=glm::dot(relative,relative)+.001f,"Air drag added energy in the air rest frame");
        Require(std::abs(next.x-velocity.x)<1.e-6f && glm::dot(after,relative)>=-.001f,
            "Transverse drag changed tangential velocity or overshot air velocity");
        Require(glm::length(AdvanceHairAirDrag(velocity+boost,air+boost,tangent,drag,dt)-next-boost)<1.e-5f,
            "Hair air drag is not Galilean invariant");
        Require(AdvanceHairAirDrag(air,air,tangent,drag,dt)==air,"Co-moving air accelerated hair");
    }
    Require(AdvanceHairAirDrag({0,0,0},{3,0,0},tangent,.5f,.1f)==glm::vec3(0),"Axial flow generated transverse force");
    Require(AdvanceHairAirDrag({0,0,0},{0,0,3},tangent,.5f,.1f).z>0,"Cross flow generated no force");
    std::string error;VansWindRuntime weather;
    Require(weather.ApplySettings({0,1,3,.3f,.5f},error),error.c_str());weather.Update(1000);
    auto sample=weather.SampleWind();const std::array<float,3> point{.13f,.21f,.37f};
    const auto at=[&](std::array<float,3> p,double t) {const auto v=sample.VelocityAt(p,t);return glm::vec3(v[0],v[1],v[2]);};
    const auto velocity=at(point,sample.timeSeconds);
    auto near=point;near[0]+=.00001f;
    Require(glm::length(at(near,sample.timeSeconds)-velocity)<.001f,"Nearby hair samples have uncorrelated wind");
    float divergence=0;const float epsilon=.001f;
    for(unsigned axis=0;axis<3;++axis){auto a=point,b=point;a[axis]-=epsilon;b[axis]+=epsilon;
        divergence+=(at(b,sample.timeSeconds)[axis]-at(a,sample.timeSeconds)[axis])/(2*epsilon);}
    Require(std::abs(divergence)<.01f,"Procedural turbulent flow is not divergence free");
    const auto mean=sample.VelocityMetersPerSecond();
    const auto normalized=(velocity-glm::vec3(mean[0],mean[1],mean[2]))/sample.speedMetersPerSecond;
    Require(weather.ApplySettings({0,1,7,.3f,.5f},error),error.c_str());sample=weather.SampleWind();
    Require(glm::length((at(point,sample.timeSeconds)-glm::vec3(0,0,7))/7.f-normalized)<1.e-5f,
        "Changing wind speed jumped turbulence phase instead of integrating advection");
    Require(weather.ApplySettings({0,1,0,.3f,.5f},error),error.c_str());sample=weather.SampleWind();
    Require(at(point,sample.timeSeconds)==glm::vec3(0),"Calm weather synthesized artificial wind");
    VansHairSimulationSettings comovingSettings;comovingSettings.gravity=glm::vec3(0);
    auto comoving=Make(comovingSettings);float transient=0;
    for(unsigned frame=0;frame<600;++frame)
    {
        const glm::vec3 translation(0,0,float(frame+1)/120);
        Advance(comoving,1.f/60,glm::translate(glm::mat4(1),translation),{},glm::vec3(0,0,.5f));
        const auto offset=comoving.Positions().back()-translation-Guide().points.back();
        transient=std::max(transient,glm::length(offset));
        if(frame==599)Require(glm::length(offset)<.0005f,"Structural damping left false wind deflection in a co-moving frame");
    }
    Require(transient>.0001f,"Uniform moving-head test suppressed start-up inertia");
    float turbulentRms=0,laminarRms=0;glm::vec3 at60(0);
    for(float fps:{60.f,120.f,30.f,14.f,10.f})for(float intensity:{0.f,.3f})
    {
        VansHairSimulationSettings settings;settings.gravity=glm::vec3(0);
        auto hair=Make(settings);VansWindRuntime flow;
        Require(flow.ApplySettings({0,1,3,intensity,.5f},error),error.c_str());
        glm::dvec3 sum(0),squares(0);unsigned count=0;float stretch=1;
        for(unsigned frame=0;frame<unsigned(12*fps);++frame)
        {
            flow.Update(1/fps);
            Require(hair.Advance(1/fps,{glm::mat4(1)},{},flow.SampleWind(),false,error),error.c_str());
            Require(!hair.Diagnostics().reset && hair.Diagnostics().droppedSeconds==0,"Turbulence caused a slow-frame reset");
            stretch=std::max(stretch,hair.Diagnostics().maximumStretchRatio);
            Require(glm::length(hair.Positions()[0])+glm::length(hair.Positions()[1]-Guide().points[1])<1.e-6f,
                "Turbulence moved a fixed hair attachment");
            if(frame>=unsigned(6*fps)){const glm::dvec3 tip(hair.Positions().back());sum+=tip;squares+=tip*tip;++count;}
        }
        const auto variance=glm::max(squares/double(count)-(sum/double(count))*(sum/double(count)),glm::dvec3(0));
        const float rms=float(std::sqrt(variance.x+variance.y+variance.z));
        Require(stretch<1.15f,"Aerodynamic force exceeded hair length budget");
        if(fps==60){if(intensity==0)laminarRms=rms;else{turbulentRms=rms;at60=hair.Positions().back();}}
        if(fps==120 && intensity>0)Require(glm::length(hair.Positions().back()-at60)<.0001f,"Turbulent wind depends on display FPS");
        std::cout<<"[HairAerodynamics] fps="<<fps<<" turbulence="<<intensity<<" settled_tip_rms_m="<<rms<<" stretch="<<stretch<<'\n';
    }
    Require(turbulentRms>.0001f && turbulentRms>laminarRms*5,"Turbulent air did not create sustained physical hair motion");
    std::cout<<"HAIR_AERODYNAMICS_PASS relativeDrag=pass energy=pass transverse=pass coherentFlow=pass phaseContinuity=pass\n";
}
}

bool RunHairPhysicsContractTests(const std::string& scenePath, const std::string& modelPath, const std::string& weightReportPath)
{
    try
    {
        TestHairAerodynamics();
        TestHairReinitialization();
        TestRecordedHairContact();
        TestHairPrecisionBudgets();
        // PhysX 的上一个固定步速度不能反推出当前动画查询姿态的上一帧端点。
        VansEngine::VansSecondaryMotionCollisionHistory history;
        VansEngine::VansSecondaryMotionCollisionSnapshot first;
        VansEngine::VansSecondaryMotionCapsule body;
        body.colliderIdentity = 41; body.a = body.b = glm::vec3(1,2,3);
        body.previousA = body.a; body.previousB = body.b; body.radius = .1f;
        first.capsules.push_back(body);
        body.colliderIdentity = 42; body.a.x = body.b.x = 10;
        body.previousA = body.a; body.previousB = body.b;
        first.capsules.push_back(body);
        history.Resolve(first, 0, true);
        auto moved = first;
        std::reverse(moved.capsules.begin(), moved.capsules.end());
        for (auto& c : moved.capsules)
        {
            c.a.x += .25f; c.b.x += .25f;
            c.previousA = c.a; c.previousB = c.b;
            c.velocityA = c.velocityB = glm::vec3(4000,0,0);
        }
        history.Resolve(moved, 1.f/24, false);
        Require(moved.capsules[0].previousA == first.capsules[1].a &&
            moved.capsules[1].previousB == first.capsules[0].b,
            "Collision history used fixed-step velocity or query order instead of sampled geometry");
        auto paused = moved;
        paused.capsules[0].a.x += 5;
        history.Resolve(paused, 0, false);
        auto resumed = moved;
        history.Resolve(resumed, 1.f/120, false);
        Require(resumed.capsules[0].previousA == moved.capsules[0].a,
            "Zero-time render preparation replaced moving collision history");
        VansEngine::VansSecondaryMotionCollisionSnapshot empty;
        history.Resolve(empty, 1.f/60, false);
        for (auto& c : resumed.capsules) { c.previousA = c.a; c.previousB = c.b; }
        history.Resolve(resumed, 1.f/60, false);
        Require(resumed.capsules[0].previousA == resumed.capsules[0].a,
            "Re-entering collider retained departed geometry");

        // 根部必须精确为一，发梢为零；整条过渡连续且单调。
        float previousRoot = 1;
        for (int sample = 0; sample <= 1000; ++sample)
        {
            const float weight = Vans::HairRootAttachmentWeight(sample/1000.f, 7, 1);
            Require(weight >= 0 && weight <= previousRoot && previousRoot-weight < .002f,
                "Root-to-tip attachment contains a binary jump or nonmonotonic weight");
            previousRoot = weight;
        }
        Require(Vans::HairRootAttachmentWeight(0,7,1) == 1 &&
            Vans::HairRootAttachmentWeight(1.f/7,7,1) == 1 && previousRoot == 0,
            "Root/tangent must be fully fixed and the tip must have no rigid attachment");
        Require(Vans::CombineHairAttachmentWeights(.5f,.5f) == .75f,
            "Root and inner-card attachments must combine continuously");
        auto simulation = Make();
        auto reference = Guide();
        for (std::size_t i = 0; i < simulation.SegmentTransforms().size(); ++i)
        {
            const auto p = glm::vec3(simulation.SegmentTransforms()[i] * glm::vec4(reference.points[i], 1));
            Require(glm::length(p - reference.points[i]) < 1e-6f, "Rest segment reconstruction changed geometry");
        }
        for (int i = 0; i < 240; ++i) Advance(simulation, 1.0f / 240.0f);
        Require(simulation.Positions().back().y < -0.001f, "Gravity must move the free hair tip");
        Require(glm::length(simulation.Positions()[0] - reference.points[0]) < 1e-6f &&
            glm::length(simulation.Positions()[1] - reference.points[1]) < 1e-6f, "Root and root tangent must remain attached");
        Require(simulation.Diagnostics().maximumStretchRatio < 1.10f,
            "Production hair exceeded the 10 percent stability budget");
        const auto pausedPositions = simulation.Positions();
        Advance(simulation, 0.0f);
        Require(simulation.Positions() == pausedPositions, "Pause advanced the solver");
        auto betweenSteps = Make();
        Advance(betweenSteps, 0.001f, glm::translate(glm::mat4(1), glm::vec3(0, 0.01f, 0)));
        Require(betweenSteps.Diagnostics().steps == 0 &&
            glm::length(betweenSteps.Positions()[0] - glm::vec3(0, 0.01f, 0)) < 1e-6f,
            "Root attachment lagged behind the presentation frame between fixed ticks");

        auto at30 = Make(), at60 = Make(), at120 = Make();
        auto fractionalMotion = Make();
        float motionTime = 0, motionStretch = 1;
        for (int i = 0; i < 240; ++i)
        {
            const float rates[] = {1.f/120, 1.f/45, 1.f/60, 1.f/24};
            const auto dt = rates[i % 4]; motionTime += dt;
            Advance(fractionalMotion, dt, glm::translate(glm::mat4(1), glm::vec3(0,0,6*motionTime)));
            if (i > 60) motionStretch = std::max(motionStretch, fractionalMotion.Diagnostics().maximumStretchRatio);
        }
        std::cout << "[HairMotion] fractional_step_stretch=" << motionStretch << '\n';
        Require(motionStretch < 1.15f, "Presentation-only root movement stretched a running guide between fixed ticks");
        for (int i = 0; i < 30; ++i) Advance(at30, 1.0f / 30.0f);
        for (int i = 0; i < 60; ++i) Advance(at60, 1.0f / 60.0f);
        for (int i = 0; i < 120; ++i) Advance(at120, 1.0f / 120.0f);
        Require(glm::length(at30.Positions().back() - at60.Positions().back()) < 1e-5f &&
            glm::length(at30.Positions().back() - at120.Positions().back()) < 1e-5f, "Fixed-step result depends on presentation rate");

        // 常见慢帧继续有界追赶；超过四个 1/30 秒子步的停顿显式重置。
        for (const float rate : {14.5f, 14.0f, 10.0f})
        {
            auto calm = Make(), windy = Make(), moving = Make();
            float time = 0, windDifference = 0, movementDifference = 0;
            float calmStretch = 1, windStretch = 1, movementStretch = 1;
            for (int frame = 0; frame < 90; ++frame)
            {
                const float dt = 1 / rate; time += dt;
                Advance(calm, dt);
                Advance(windy, dt, glm::mat4(1), {}, glm::vec3(0,0,2));
                const auto head = glm::translate(glm::mat4(1), glm::vec3(0,0,2*time));
                Advance(moving, dt, head);
                for (const auto* sample : {&calm,&windy,&moving})
                    Require(!sample->Diagnostics().reset && sample->Diagnostics().steps > 0 &&
                        sample->Diagnostics().steps <= Vans::VansHairSimulationSettings{}.maximumSteps && sample->Diagnostics().droppedSeconds == 0,
                        "Sustained slow frames reset hair or exceeded its bounded substep budget");
                Require(glm::length(moving.Positions()[0] - glm::vec3(head*glm::vec4(reference.points[0],1))) < 1e-5f,
                    "Slow-frame hair root lagged behind the moving head");
                windDifference = std::max(windDifference, glm::length(windy.Positions().back() - calm.Positions().back()));
                movementDifference = std::max(movementDifference,
                    glm::length(moving.Positions().back() - glm::vec3(0,0,2*time) - calm.Positions().back()));
                calmStretch = std::max(calmStretch, calm.Diagnostics().maximumStretchRatio);
                windStretch = std::max(windStretch, windy.Diagnostics().maximumStretchRatio);
                movementStretch = std::max(movementStretch, moving.Diagnostics().maximumStretchRatio);
                if (!(windy.Diagnostics().maximumStretchRatio < 1.15f && moving.Diagnostics().maximumStretchRatio < 1.15f))
                    std::cout << "[HairSlowFrameFailure] fps=" << rate << " frame=" << frame
                        << " calmStretch=" << calm.Diagnostics().maximumStretchRatio
                        << " windStretch=" << windy.Diagnostics().maximumStretchRatio
                        << " movementStretch=" << moving.Diagnostics().maximumStretchRatio
                        << " steps=" << moving.Diagnostics().steps << std::endl;
                Require(windy.Diagnostics().maximumStretchRatio < 1.15f && moving.Diagnostics().maximumStretchRatio < 1.15f,
                    "Adaptive hair substeps caused excessive guide stretch");
            }
            Require(windDifference > .001f && movementDifference > .001f,
                "Slow-frame hair lost wind response or movement inertia");
            std::cout << "[HairSlowFrame] fps=" << rate << " wind=" << windDifference << " movement=" << movementDifference
                << " calmStretch=" << calmStretch << " windStretch=" << windStretch
                << " movementStretch=" << movementStretch << '\n';
        }

        // 低频积分的两次渲染采样应平滑过渡，零时间暂停不能改变插值相位。
        auto smooth = Make();
        const float tick = Vans::VansHairSimulationSettings{}.fixedStep;
        Advance(smooth,tick);
        const auto previousTickTip=smooth.Positions().back();
        Advance(smooth,tick*.5f);
        const auto midpoint=smooth.Positions().back();
        Require(smooth.Diagnostics().steps==0 && midpoint.y<previousTickTip.y,
            "High-rate presentation held the last60Hz pose instead of interpolating");
        Advance(smooth,0);
        Require(smooth.Positions().back()==midpoint,"Pause advanced hair presentation interpolation");
        Advance(smooth,tick*.5f);
        const auto currentTickTip=smooth.Positions().back();
        Require(glm::length(midpoint-(previousTickTip+currentTickTip)*.5f)<1.e-6f,
            "Hair presentation interpolated integrator roots or skipped a fixed-step pose");
        Advance(smooth,.2f);
        Require(smooth.Diagnostics().reset && smooth.Diagnostics().steps==0 &&
            smooth.Diagnostics().droppedSeconds>.19f,"Hair catch-up exceeded the bounded hitch budget");

        const auto teleported = glm::translate(glm::mat4(1), glm::vec3(10, 2, -3));
        Advance(simulation, 1.0f / 60.0f, teleported);
        Require(simulation.Diagnostics().reset &&
            glm::length(simulation.Positions().back() - (reference.points.back() + glm::vec3(10, 2, -3))) < 1e-5f,
            "Teleport must reset velocity and restore attached pose");
        Advance(simulation, std::numeric_limits<float>::max(), teleported);
        Require(simulation.Diagnostics().reset && simulation.Diagnostics().steps == 0, "Hitch exceeded bounded step budget");

        std::string error;
        // Scalp coverage can attach an interior portion of a lock, while its
        // remaining end still responds to gravity. This is independent of UV roots.
        Vans::VansHairAttachmentRegion middle;
        middle.guides = {0};
        middle.center = Guide().points[4]; middle.radius = .012f; middle.falloff = .025f;
        Vans::VansHairSimulation interior;
        Require(interior.Initialize({Guide()}, {}, error, {middle}), error.c_str());
        Require(interior.Advance(0, {glm::mat4(1)}, {}, {}, true, error), error.c_str());
        for (int i = 0; i < 240; ++i) Advance(interior, 1.f/240);
        Require(glm::length(interior.Positions()[4] - Guide().points[4]) < 1e-6f,
            "An interior scalp anchor drifted despite a full attachment weight");
        Require(interior.Positions().back().y < -.001f, "Scalp anchoring froze the free hair tip");
        auto outerGuide = Guide();
        for (auto& p : outerGuide.points) p.z += .003f;
        Vans::VansHairSimulation layeredGuides;
        Require(layeredGuides.Initialize({Guide(),outerGuide}, {}, error, {middle}), error.c_str());
        Require(layeredGuides.Advance(0, {glm::mat4(1),glm::mat4(1)}, {}, {}, true, error), error.c_str());
        for (int i = 0; i < 240; ++i)
            Require(layeredGuides.Advance(1.f/240, {glm::mat4(1),glm::mat4(1)}, {}, {}, false, error), error.c_str());
        Require(layeredGuides.Positions()[12].y < -.001f && std::abs(layeredGuides.Positions()[4].y) < 1e-6f,
            "An inner-card scalp attachment also fixed a neighbouring outer guide");
        for (int i = 0; i < 60; ++i)
        {
            const auto moving = glm::translate(glm::mat4(1), glm::vec3(0,.001f*i,0)) *
                glm::rotate(glm::mat4(1), .01f*i, glm::vec3(0,0,1));
            Advance(interior, i % 2 ? .001f : 1.f/60, moving);
            Require(glm::length(interior.Positions()[4] - glm::vec3(moving*glm::vec4(Guide().points[4],1))) < 1e-5f,
                "Interior attachment failed to follow the head between fixed steps");
        }
        auto invalidRegion = middle; invalidRegion.radius = -1;
        Require(!interior.Initialize({Guide()}, {}, error, {invalidRegion}) && interior.Positions().size() == 8,
            "Invalid scalp region destroyed the previous simulation");
        invalidRegion = middle; invalidRegion.falloff = 0;
        Require(!Vans::ValidateHairAttachments({invalidRegion},error), "A binary scalp attachment without smooth falloff was accepted");
        Require(Vans::HairAttachmentWeight(middle.center, middle) == 1 &&
            Vans::HairAttachmentWeight(middle.center + glm::vec3(.1f,0,0), middle) == 0,
            "Scalp region leaked outside its bounded model-space volume");
        Require(!simulation.Advance(-1.0f, {teleported}, {}, {}, false, error), "Negative frame time accepted");
        Require(!simulation.Advance(0.01f, {glm::scale(glm::mat4(1), glm::vec3(2))}, {}, {}, false, error), "Unbaked attachment scale accepted");
        auto invalidGuide = Guide(); invalidGuide.points[2] = invalidGuide.points[1];
        Require(!simulation.Initialize({invalidGuide}, {}, error), "Degenerate guide accepted");
        Require(simulation.Positions().size() == 8, "Invalid edit destroyed the previous simulation");
        Vans::VansHairSimulationSettings invalid;
        for (const float badFalloff : {0.f, -1.f, 1.01f, std::numeric_limits<float>::quiet_NaN()})
        {
            invalid.rootAttachmentFalloff = badFalloff;
            Require(!Vans::VansHairSimulation::Validate(invalid,error), "Invalid root attachment falloff accepted");
        }
        invalid = {};
        invalid.gravity.x = std::numeric_limits<float>::quiet_NaN();
        Require(!Vans::VansHairSimulation::Validate(invalid, error), "NaN force accepted");

        auto colliding = Make();
        Vans::VansHairCollisionCapsule collider;
        collider.a = collider.b = collider.previousA = collider.previousB = glm::vec3(0.15f, -0.04f, 0.0f);
        collider.radius = 0.035f;
        bool contact = false;
        for (int i = 0; i < 120; ++i)
        {
            Advance(colliding, 1.0f / 120.0f, glm::mat4(1), {collider});
            contact |= colliding.Diagnostics().contacts > 0;
            for (std::size_t p = 2; p < colliding.Positions().size(); ++p)
                Require(glm::length(colliding.Positions()[p] - collider.a) >= 0.0369f, "Particle penetrated body proxy");
        }
        Require(contact, "Collision fixture never made contact");
        Vans::VansHairSimulationSettings edgeSettings;
        edgeSettings.gravity = glm::vec3(0);
        auto edgeContact = Make(edgeSettings);
        collider.a = collider.b = collider.previousA = collider.previousB = glm::vec3(0.1375f, 0, 0);
        collider.radius = 0.004f;
        Advance(edgeContact, edgeSettings.fixedStep, glm::mat4(1), {collider});
        Require(edgeContact.Diagnostics().contacts > 0, "Small collider passed between guide particles");
        const auto edgeA = edgeContact.Positions()[5], edgeB = edgeContact.Positions()[6];
        const auto edgeDirection = edgeB - edgeA;
        const float edgeT = glm::clamp(glm::dot(collider.a - edgeA, edgeDirection) / glm::dot(edgeDirection, edgeDirection), 0.0f, 1.0f);
        Require(glm::length(edgeA + edgeT * edgeDirection - collider.a) >= 0.0059f, "Guide segment penetrated a small sphere");

        auto embeddedRoot = Make(edgeSettings);
        collider.a = collider.b = collider.previousA = collider.previousB = glm::vec3(0.026f, 0, 0);
        collider.radius = 0.02f;
        for (int i = 0; i < 120; ++i) Advance(embeddedRoot, 1.0f / 120.0f, glm::mat4(1), {collider});
        Require(embeddedRoot.Diagnostics().maximumStretchRatio < 1.1f,
            "Contact near an embedded pinned endpoint amplified a free edge");
        auto embeddedScalp = Make(edgeSettings);
        collider.radius = 0.14f;
        for (int i = 0; i < 120; ++i) Advance(embeddedScalp, 1.0f / 120.0f, glm::mat4(1), {collider});
        Require(embeddedScalp.Diagnostics().maximumStretchRatio < 1.1f,
            "Authored scalp embedding stretched short attached segments");
        Vans::VansHairGuide curvedScalp;
        for (int i = 0; i < 8; ++i)
            curvedScalp.points.emplace_back(.1f * std::cos(i * .25f), .1f * std::sin(i * .25f), 0);
        Vans::VansHairSimulation curved;
        Require(curved.Initialize({curvedScalp}, edgeSettings, error), error.c_str());
        collider.a = collider.b = collider.previousA = collider.previousB = glm::vec3(0);
        Require(curved.Advance(0, {glm::mat4(1)}, {collider}, {}, true, error), error.c_str());
        for (int i = 0; i < 120; ++i) Advance(curved, 1.0f / 120.0f, glm::mat4(1), {collider});
        for (std::size_t i = 0; i < curvedScalp.points.size(); ++i)
            Require(glm::length(curved.Positions()[i] - curvedScalp.points[i]) < 1e-5f,
                "Embedded curved rest edges generated artificial contact motion");

        Vans::VansHairSimulationSettings windSettings;
        windSettings.gravity = glm::vec3(0);
        Vans::VansWindRuntime weatherWind;
        const Vans::IVansWindProvider& provider = weatherWind;
        Require(weatherWind.ApplySettings({0, 1, 3}, error), error.c_str());
        const auto airVelocity = [&]() {
            const auto v = provider.SampleWind().VelocityMetersPerSecond();
            return glm::vec3(v[0], v[1], v[2]);
        };
        auto windy = Make(windSettings);
        for (int i = 0; i < 120; ++i) Advance(windy, 1.0f / 120.0f, glm::mat4(1), {}, airVelocity());
        Require(windy.Positions().back().z > 0.001f, "Wind did not affect the hair");
        Require(weatherWind.ApplySettings({0, -1, 3}, error), error.c_str());
        for (int i = 0; i < 240; ++i) Advance(windy, 1.0f / 120.0f, glm::mat4(1), {}, airVelocity());
        Require(windy.Positions().back().z < -0.001f, "Live weather reversal did not reverse hair displacement");
        Require(weatherWind.ApplySettings({0, 1, 0}, error), error.c_str());
        for (int i = 0; i < 360; ++i) Advance(windy, 1.0f / 120.0f, glm::mat4(1), {}, airVelocity());
        Require(std::abs(windy.Positions().back().z) < 0.0001f, "Calm weather did not let hair settle");
        const auto unchanged = windy.Positions();
        Require(!windy.Advance(.01f, {glm::mat4(1)}, {},
            UniformWind(glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0)), false, error) &&
            windy.Positions() == unchanged, "Invalid frame air velocity mutated hair state");
        Require(weatherWind.ApplySettings({0, 1, 3}, error), error.c_str());
        Vans::VansHairSurface surface;
        surface.positions = {{0,0,-0.01f}, {0,0,0.01f}, {0.1f,0,-0.01f}, {0.1f,0,0.01f},
            {0.2f,-0.05f,-0.01f}, {0.2f,-0.05f,0.01f}};
        surface.uvs = {{0,0},{1,0},{0,0.5f},{1,0.5f},{0,1},{1,1}};
        surface.triangles = {0,1,2,1,3,2,2,3,4,3,5,4};
        std::vector<Vans::VansHairGuide> generated;
        Require(Vans::VansHairGuideBinding::Generate(surface, 24, 5, true, generated, error), error.c_str());
        Require(generated.size() == 1 && generated[0].points.size() == 5 &&
            glm::length(generated[0].points[2] - glm::vec3(0.1f,0,0)) < 1e-6f,
            "Guide generation lost the curved card centreline");
        std::vector<Vans::VansHairVertexInfluence> influences;
        Vans::VansHairSurface gradient;
        for (int row = 0; row <= 4000; ++row)
        {
            const float t = row/4000.f;
            gradient.positions.push_back({.175f*t,0,-.01f}); gradient.positions.push_back({.175f*t,0,.01f});
            gradient.uvs.push_back({0,t}); gradient.uvs.push_back({1,t});
            if (row) for (const auto index : {2*row-2,2*row-1,2*row,2*row-1,2*row+1,2*row})
                gradient.triangles.push_back(index);
        }
        std::vector<Vans::VansHairVertexInfluence> gradientBinding;
        Require(Vans::VansHairGuideBinding::Bind(gradient,{Guide()},true,gradientBinding,error),error.c_str());
        float previousOffset = 0;
        for (std::size_t v = 0; v < gradientBinding.size(); v += 2)
        {
            const auto& influence = gradientBinding[v];
            const float root = Vans::HairRootAttachmentWeight(gradient.uvs[v].y,7,
                Vans::VansHairSimulationSettings{}.rootAttachmentFalloff);
            Require(std::abs(influence.rootAttachmentWeight-root) < 1e-6f &&
                std::abs(influence.weights[3]-root) < 1e-6f, "Model vertices did not receive the continuous solver root profile");
            float offset = 0, sum = 0;
            for (std::size_t i = 0; i < 4; ++i)
            { sum += influence.weights[i]; if (influence.segments[i] != 0) offset += .02f*influence.weights[i]; }
            Require(std::abs(sum-1) < 1e-6f && std::abs(offset-previousOffset) < .0001f,
                "Deformed vertices jumped between the fixed root and freely simulated length");
            previousOffset = offset;
        }
        Require(Vans::VansHairGuideBinding::Bind(surface, generated, true, influences, error), error.c_str());
        std::vector<Vans::VansHairVertexInfluence> longerFade, shorterFade;
        Require(Vans::VansHairGuideBinding::Bind(surface,generated,true,longerFade,error,{},1.f),error.c_str());
        Require(Vans::VansHairGuideBinding::Bind(surface,generated,true,shorterFade,error,{},.5f),error.c_str());
        Require(shorterFade[0].rootAttachmentWeight == 1 && shorterFade[4].rootAttachmentWeight == 0 &&
            shorterFade[2].rootAttachmentWeight < longerFade[2].rootAttachmentWeight,
            "Changing rootAttachmentFalloff did not shorten the smooth release length");
        Vans::VansHairAttachmentRegion authored;
        Require(Vans::VansHairGuideBinding::CreateAttachment(surface, generated, 0, authored, error), error.c_str());
        std::vector<Vans::VansHairVertexInfluence> authoredBinding;
        Require(Vans::VansHairGuideBinding::Bind(surface, generated, true, authoredBinding, error, {authored}),
            "An attachment authored from the model did not resolve back onto its source card");
        auto scalpRegion = middle;
        scalpRegion.cardAnchor = surface.positions[2]; scalpRegion.cardUV = surface.uvs[2];
        scalpRegion.center = {0.1f,0,0}; scalpRegion.radius = .011f; scalpRegion.falloff = .02f;
        std::vector<Vans::VansHairVertexInfluence> attachedInfluences;
        Require(Vans::VansHairGuideBinding::Bind(surface, generated, true, attachedInfluences, error, {scalpRegion}), error.c_str());
        for (std::size_t v : {2u,3u})
            for (std::size_t i = 0; i < 4; ++i)
                Require(attachedInfluences[v].weights[i] == 0 || attachedInfluences[v].segments[i] == 0,
                    "Interior scalp vertices retained freely simulated segment influences");
        Require(attachedInfluences[4].segments == influences[4].segments && attachedInfluences[4].weights == influences[4].weights,
            "A scalp attachment altered an unrelated free vertex");
        auto layers = surface;
        for (const auto& p : surface.positions) layers.positions.push_back(p + glm::vec3(0,0,.003f));
        layers.uvs.insert(layers.uvs.end(), surface.uvs.begin(), surface.uvs.end());
        for (const auto index : surface.triangles) layers.triangles.push_back(index + static_cast<std::uint32_t>(surface.positions.size()));
        std::vector<Vans::VansHairVertexInfluence> unboundLayers, boundLayers;
        auto surfaceOuterGuide = generated.front();
        for (auto& p : surfaceOuterGuide.points) p.z += .003f;
        const std::vector<Vans::VansHairGuide> layerCurves{generated.front(),surfaceOuterGuide};
        Require(Vans::VansHairGuideBinding::Bind(layers, layerCurves, true, unboundLayers, error), error.c_str());
        Require(Vans::VansHairGuideBinding::Bind(layers, layerCurves, true, boundLayers, error, {scalpRegion}), error.c_str());
        for (std::size_t v = surface.positions.size(); v < layers.positions.size(); ++v)
        {
            Require(boundLayers[v].attachmentWeight == 0, "Scalp constraints leaked onto an overlapping outer hair card");
            for (std::size_t i = 0; i < 4; ++i)
                Require(boundLayers[v].weights[i] == 0 || boundLayers[v].segments[i] >= generated.front().points.size()-1,
                    "An outer vertex indirectly inherited an attached inner guide");
        }
        Vans::VansHairSimulation layeredCardMotion;
        Require(layeredCardMotion.Initialize(layerCurves, {}, error, {scalpRegion}), error.c_str());
        Require(layeredCardMotion.Advance(0, {glm::mat4(1),glm::mat4(1)}, {}, {}, true, error), error.c_str());
        for (int i = 0; i < 120; ++i)
            Require(layeredCardMotion.Advance(1.f/120, {glm::mat4(1),glm::mat4(1)}, {}, {}, false, error), error.c_str());
        for (const auto localVertex : {2u,4u})
        {
            const auto outerVertex = surface.positions.size()+localVertex;
            glm::vec4 movingOuter(0);
            for (std::size_t i = 0; i < 4; ++i)
                movingOuter += boundLayers[outerVertex].weights[i] * layeredCardMotion.SegmentTransforms()[boundLayers[outerVertex].segments[i]] *
                    glm::vec4(layers.positions[outerVertex],1);
            // 中段有渐弱的根部跟随，允许小幅运动；自由梢仍应明显下垂。
            Require(movingOuter.y < layers.positions[outerVertex].y + (localVertex == 2 ? -.00001f : -.001f),
                "An outer hair middle/tip remained locked through an inner guide binding");
        }
        Vans::VansHairSimulation attachedCard;
        Require(attachedCard.Initialize(generated, windSettings, error, {scalpRegion}), error.c_str());
        Require(attachedCard.Advance(0, {glm::mat4(1)}, {}, {}, true, error), error.c_str());
        auto headPose = glm::mat4(1);
        for (int frame = 0; frame < 90; ++frame)
        {
            headPose = glm::translate(glm::mat4(1), glm::vec3(.002f*frame,0,0)) *
                glm::rotate(glm::mat4(1), .003f*frame, glm::vec3(0,1,0));
            Advance(attachedCard, 1.f/60, headPose, {}, airVelocity());
        }
        for (std::size_t v : {2u,3u})
        {
            glm::vec4 output(0);
            for (std::size_t i = 0; i < 4; ++i)
                output += attachedInfluences[v].weights[i] * attachedCard.SegmentTransforms()[attachedInfluences[v].segments[i]] *
                    glm::vec4(surface.positions[v],1);
            Require(glm::length(glm::vec3(output - headPose*glm::vec4(surface.positions[v],1))) < 1e-5f,
                "A model-space scalp vertex exposed the skin while its head moved under wind");
        }
        Vans::VansHairSurface expanded;
        for (const auto index : surface.triangles)
        {
            expanded.triangles.push_back(static_cast<std::uint32_t>(expanded.positions.size()));
            expanded.positions.push_back(surface.positions[index]);
            expanded.uvs.push_back(surface.uvs[index]);
        }
        std::vector<Vans::VansHairGuide> expandedGuides;
        Require(Vans::VansHairGuideBinding::Generate(expanded, 24, 5, true, expandedGuides, error), error.c_str());
        Require(expandedGuides.size() == generated.size() && expandedGuides.front().points == generated.front().points,
            "Split render vertices fragmented the physical card or biased its centreline");
        std::vector<Vans::VansHairVertexInfluence> expandedInfluences;
        Require(Vans::VansHairGuideBinding::Bind(expanded, expandedGuides, true, expandedInfluences, error), error.c_str());
        for (std::size_t i = 0; i < expanded.triangles.size(); ++i)
        {
            const auto& source = influences[surface.triangles[i]];
            Require(expandedInfluences[i].segments == source.segments && expandedInfluences[i].weights == source.weights,
                "Split render vertices changed longitudinal skin influences");
        }
        for (std::size_t v = 0; v < influences.size(); ++v)
        {
            float sum = 0.0f;
            for (std::size_t w = 0; w < 4; ++w)
            {
                sum += influences[v].weights[w];
                if (v < 2 && influences[v].weights[w] > 0)
                    Require(influences[v].segments[w] == 0, "Root vertex has a free-segment influence");
            }
            Require(std::abs(sum - 1.0f) < 1e-6f, "Hair binding weights are not normalized");
        }
        auto crossingGuide = generated.front();
        std::reverse(crossingGuide.points.begin(), crossingGuide.points.end());
        Require(Vans::VansHairGuideBinding::Bind(surface, {generated.front(), crossingGuide}, true, influences, error), error.c_str());
        for (std::size_t v = 0; v < 2; ++v)
            for (std::size_t w = 0; w < 4; ++w)
                if (influences[v].weights[w] > 0)
                    Require(influences[v].segments[w] == 0 || influences[v].segments[w] == 4,
                        "A neighbouring guide tip pulled a root vertex away from the scalp");
        auto data = Vans::VansDefaultHairPhysicsData();
        Vans::VansSceneHairPhysicsConfig config;
        Require(Vans::VansReadHairPhysicsData(data, config, error), error.c_str());
        Require(config.simulation.fixedStep==1.f/60 && config.simulation.maximumSteps==4 && config.simulation.iterations==2,
            "Native, current-schema codec and Editor authoring defaults disagree on the production hair budget");
        *Vans::FindObjectField(data, "guides") = Vans::VansWriteHairGuides(generated);
        Require(Vans::VansReadHairPhysicsData(data, config, error) && config.guides.size() == 1,
            "Hair authoring guide round trip failed");
        using Value = Vans::VansSerializedValue;
        auto obsoleteWind = data;
        Vans::SetSerializedObjectField(*Vans::FindObjectField(obsoleteWind, "simulation"), "windVelocity",
            Value::Array({Value::Float(3), Value::Float(0), Value::Float(0)}));
        Require(!Vans::VansReadHairPhysicsData(obsoleteWind, config, error), "Hair component still accepts its removed local wind source");
        *Vans::FindObjectField(*Vans::FindObjectField(data,"simulation"),"rootAttachmentFalloff") = Value::Float(.75f);
        Require(Vans::VansReadHairPhysicsData(data, config, error) && config.simulation.rootAttachmentFalloff == .75f,
            "Root fade edit was lost in component serialization");
        auto missingFade = data;
        auto& fields = Vans::FindObjectField(missingFade,"simulation")->objectFields;
        fields.erase(std::remove_if(fields.begin(),fields.end(),[](const auto& field) { return field.first == "rootAttachmentFalloff"; }),fields.end());
        Require(!Vans::VansReadHairPhysicsData(missingFade,config,error), "Missing current root profile field silently used a fallback");
        *Vans::FindObjectField(data, "attachments") = Vans::VansWriteHairAttachments({scalpRegion});
        Require(Vans::VansReadHairPhysicsData(data, config, error) && config.attachments.size() == 1 &&
            std::abs(config.attachments.front().radius - .011f) < 1e-7f,
            "Scalp authoring regions did not survive the shared current-schema decoder");
        data.objectFields.push_back({"version", Vans::VansSerializedValue::Int(1)});
        Require(!Vans::VansReadHairPhysicsData(data, config, error), "Hair schema accepted a version compatibility field");
        if (!scenePath.empty())
        {
            std::ifstream input(scenePath); Require(bool(input), "Offline scene could not be read");
            const auto scene = nlohmann::json::parse(input);
            std::size_t configured = 0;
            for (const auto& entity : scene.at("entities")) for (const auto& component : entity.at("components"))
            {
                if (component.at("type") != "HairPhysics") continue;
                Vans::VansSceneHairPhysicsConfig actual;
                Require(Vans::VansReadHairPhysicsData(Vans::DecodeSerializedValueJson(component.at("data")), actual, error), error.c_str());
                if (!modelPath.empty())
                {
                    std::ifstream model(modelPath); Require(bool(model), "Offline card model could not be read");
                    std::vector<glm::vec3> positions;
                    std::vector<glm::vec2> uvs;
                    Vans::VansHairSurface actualSurface;
                    const auto packed = [](float value) { return glm::unpackHalf1x16(glm::packHalf1x16(value)); };
                    std::string line;
                    while (std::getline(model,line))
                    {
                        std::istringstream row(line); std::string type; row >> type;
                        if (type == "v") { glm::vec3 p; row >> p.x >> p.y >> p.z; positions.push_back({packed(p.x),packed(p.y),packed(p.z)}); }
                        else if (type == "vt") { glm::vec2 uv; row >> uv.x >> uv.y; uvs.push_back({packed(uv.x),packed(1-uv.y)}); }
                        else if (type == "f")
                        {
                            std::vector<std::string> corners; std::string corner;
                            while (row >> corner) corners.push_back(corner);
                            for (std::size_t i = 1; i + 1 < corners.size(); ++i)
                                for (const auto index : {std::size_t(0),i,i+1})
                                {
                                    const auto slash = corners[index].find('/'); Require(slash != std::string::npos, "Card vertex requires UVs");
                                    const auto vertex = std::stoul(corners[index].substr(0,slash));
                                    const auto texcoord = std::stoul(corners[index].substr(slash+1));
                                    Require(vertex > 0 && vertex <= positions.size() && texcoord > 0 && texcoord <= uvs.size(), "Invalid offline OBJ index");
                                    actualSurface.triangles.push_back(static_cast<std::uint32_t>(actualSurface.positions.size()));
                                    actualSurface.positions.push_back(positions[vertex-1]); actualSurface.uvs.push_back(uvs[texcoord-1]);
                                }
                        }
                    }
                    std::vector<Vans::VansHairVertexInfluence> compiled;
                    Require(Vans::VansHairGuideBinding::Bind(actualSurface, actual.guides, actual.rootAtMinimumV,
                        compiled, error, actual.attachments, actual.simulation.rootAttachmentFalloff), error.c_str());
                    std::size_t attached = 0, rootFixed = 0, rootTransition = 0, rootFree = 0;
                    nlohmann::json report;
                    report["entityGuid"] = entity.at("id");
                    report["authoringData"] = component.at("data");
                    report["rootAttachmentFalloff"] = actual.simulation.rootAttachmentFalloff;
                    for (const auto& influence : compiled)
                    {
                        attached += influence.attachmentWeight == 1;
                        rootFixed += influence.rootAttachmentWeight == 1;
                        rootFree += influence.rootAttachmentWeight == 0;
                        rootTransition += influence.rootAttachmentWeight > 0 && influence.rootAttachmentWeight < 1;
                        if (!weightReportPath.empty())
                        {
                            report["root"].push_back(influence.rootAttachmentWeight);
                            report["scalp"].push_back(influence.attachmentWeight);
                            report["combined"].push_back(influence.weights[3]);
                        }
                    }
                    std::cout << "[HairOfflineModel] regions=" << actual.attachments.size() << " expanded_vertices=" << compiled.size()
                        << " attached_vertices=" << attached << " root_fixed=" << rootFixed << " root_transition=" << rootTransition
                        << " root_free=" << rootFree << '\n';
                    Require(rootFixed && rootTransition && rootFree, "Real model is missing fixed roots, smooth transition or free tips");
                    if (!weightReportPath.empty())
                    {
                        Require(configured == 0, "Weight report requires a single configured hair entity");
                        std::ofstream output(weightReportPath); Require(bool(output), "Cannot create offline weight report");
                        output << report.dump(); Require(bool(output), "Could not write offline weight report");
                    }
                }
                ++configured;
            }
            Require(configured > 0, "Offline scene contains no HairPhysics configuration");
        }
        std::cout << "[HairPhysics] PASS: rest reconstruction, gravity, root attachment, length, pause, fixed-step rates, teleport, hitch, validation, body contact, wind\n";
        return true;
    }
    catch (const std::exception& exception)
    {
        std::cerr << "[HairPhysics] FAIL: " << exception.what() << '\n';
        return false;
    }
}

int RunHairPhysicsReplayContractTests(const char* inputPath, const char* outputDirectory)
{
    using Json = nlohmann::json;
    try
    {
        std::ifstream input(inputPath);
        Require(bool(input), "Cannot open recorded Hair inputs");
        const auto vec = [](const Json& value) { return glm::vec3(value.at(0).get<float>(),value.at(1).get<float>(),value.at(2).get<float>()); };
        const auto matrix = [](const Json& value) {
            glm::mat4 result(1);
            for (int c=0;c<4;++c) for (int r=0;r<4;++r) result[c][r]=value.at(c*4+r).get<float>();
            return result;
        };
        std::string line,error;
        Require(bool(std::getline(input,line)), "Hair replay is empty");
        const auto header=Json::parse(line);
        Require(header.at("kind")=="header", "Hair replay is missing its author header");
        Vans::VansSceneHairPhysicsConfig config;
        Require(Vans::VansReadHairPhysicsData(Vans::DecodeSerializedValueJson(header.at("author_data")),config,error),error.c_str());
        const float scale=header.at("mesh_scale").get<float>();
        auto guides=config.guides;
        for (auto& guide:guides) for (auto& p:guide.points) p*=scale;
        auto regions=config.attachments;
        for (auto& region:regions) {region.center*=scale;region.cardAnchor*=scale;region.radius*=scale;region.falloff*=scale;}
        auto simulations=std::make_unique<std::array<Vans::VansHairSimulation,4>>();
        for (unsigned i=0;i<simulations->size();++i)
        {
            auto settings=config.simulation;
            if(i>=2){settings.fixedStep=1.f/240;settings.maximumSteps=16;settings.iterations=6;}
            Require((*simulations)[i].Initialize(guides,settings,error,regions),error.c_str());
        }
        std::filesystem::create_directories(outputDirectory);
        const auto folder=std::filesystem::path(outputDirectory);
        std::ofstream csv(folder/"replay.csv");
        csv<<"sequence,stage,production_contacts,production_no_contacts,reference_contacts,reference_no_contacts,root_error_m,tip_step_60hz_m\n";
        std::array<float,4> maximumStretch{1,1,1,1};
        std::array<double,4> advanceMilliseconds{};
        std::vector<glm::vec3> previousTips;
        std::size_t records=0,manualFrames=0;
        float maximumRootError=0,maximumTipStep=0,settledTipStep=0,time=0;
        std::uint64_t contacts=0;
        while(std::getline(input,line))
        {
            const auto entry=Json::parse(line);
            if(entry.at("kind")!="input")continue;
            const float dt=entry.at("dt").get<float>();
            const bool reset=entry.at("reset").get<bool>();
            std::vector<glm::mat4> attachments;
            for(const auto& value:entry.at("attachments")) attachments.push_back(matrix(value));
            std::vector<Vans::VansHairCollisionCapsule> colliders;
            for(const auto& value:entry.at("capsules")) colliders.push_back({vec(value.at("a")),vec(value.at("b")),
                vec(value.at("previous_a")),vec(value.at("previous_b")),value.at("radius").get<float>()});
            const auto& windValue=entry.at("wind");
            Vans::VansWindSample wind;
            wind.direction=windValue.at("direction").get<std::array<float,3>>();
            wind.speedMetersPerSecond=windValue.at("speed");wind.timeSeconds=windValue.at("time");
            wind.turbulenceIntensity=windValue.at("turbulence");wind.turbulenceLengthMeters=windValue.at("length");
            wind.advectionMeters=windValue.at("advection").get<std::array<double,3>>();
            for(unsigned i=0;i<simulations->size();++i)
            {
                const auto before=std::chrono::steady_clock::now();
                Require((*simulations)[i].Advance(dt,attachments,i%2?std::vector<Vans::VansHairCollisionCapsule>{}:colliders,wind,reset,error),error.c_str());
                advanceMilliseconds[i]+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-before).count();
                maximumStretch[i]=std::max(maximumStretch[i],(*simulations)[i].Diagnostics().maximumStretchRatio);
                Require((*simulations)[i].Diagnostics().droppedSeconds==0,"Replay dropped simulation time");
                Require(reset || !(*simulations)[i].Diagnostics().reset,"Replay reset to hide solver instability");
                for(const auto& m:(*simulations)[i].SegmentTransforms())for(int c=0;c<4;++c)for(int r=0;r<4;++r)
                    Require(std::isfinite(m[c][r]),"Replay published a nonfinite skin matrix");
            }
            auto& production=(*simulations)[0];
            contacts+=production.Diagnostics().contacts;
            float rootError=0,tipStep=0;
            std::size_t first=0;
            const auto stage=entry.at("stage").get<std::string>();
            const bool manual=stage.rfind("render_",0)!=0;
            if(manual && stage.substr(stage.find(':')+1)=="0") {time=0;previousTips.clear();}
            std::vector<glm::vec3> tips;
            const auto inverseWorld=glm::inverse(matrix(entry.at("world")));
            for(std::size_t g=0;g<guides.size();++g)
            {
                const auto target=glm::vec3(attachments[g]*glm::vec4(guides[g].points.front(),1));
                rootError=std::max(rootError,glm::length(production.Positions()[first]-target));
                const auto tip=glm::vec3(inverseWorld*glm::vec4(production.Positions()[first+guides[g].points.size()-1],1));
                if(manual && !previousTips.empty())tipStep=std::max(tipStep,glm::length(tip-previousTips[g]));
                tips.push_back(tip);first+=guides[g].points.size();
            }
            maximumRootError=std::max(maximumRootError,rootError);
            if(manual)
            {
                ++manualFrames;time+=dt;previousTips=std::move(tips);
                if(time>1)maximumTipStep=std::max(maximumTipStep,tipStep/(60*dt));
                if(time>10)settledTipStep=std::max(settledTipStep,tipStep/(60*dt));
            }
            csv<<records<<','<<stage;
            for(const auto& simulation:*simulations)csv<<','<<simulation.Diagnostics().maximumStretchRatio;
            csv<<','<<rootError<<','<<(dt>0?tipStep/(60*dt):0)<<'\n';
            ++records;
        }
        const Json summary{{"records",records},{"manual_frames",manualFrames},{"maximum_stretch",maximumStretch},
            {"advance_milliseconds",advanceMilliseconds},{"maximum_root_error_m",maximumRootError},
            {"maximum_tip_step_60hz_m",maximumTipStep},{"settled_tip_step_60hz_m",settledTipStep},{"contacts",contacts}};
        std::ofstream(folder/"summary.json")<<summary.dump(2)<<'\n';
        std::cout<<"[HairReplay] "<<summary.dump()<<'\n';
        Require(records==1908 && manualFrames==1608,"Hair replay did not cover the complete captured movement stream");
        Require(maximumRootError<.0005f,"Hair replay root drift exceeded 0.5 mm");
        Require(maximumStretch[0]<1.15f,"Hair replay stretched more than 15 percent");
        Require(maximumTipStep<.1f,"Hair replay exceeded 10 cm relative tip travel per 60 Hz interval");
        Require(settledTipStep<.03f,"Hair replay failed to settle after stopping");
        Require(contacts>0,"Hair replay never exercised body contact");
        std::cout<<"HAIR_PHYSICS_REPLAY_PASS\n";
        return 0;
    }
    catch(const std::exception& exception)
    {
        std::cerr<<"[HairReplay] FAIL: "<<exception.what()<<'\n';
        return 185;
    }
}
