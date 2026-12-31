#include "ClothEditorContractTests.h"
#include "ClothTraceAudit.h"
#include "../EngineCore/PhysicsCore/Cloth/VansClothMaterial.h"
#include "../EngineCore/PhysicsCore/Cloth/VansClothContact.h"
#include "../EngineCore/PhysicsCore/Cloth/VansClothCollision.h"

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace VansEngine;
using namespace VansEngine::Cloth;
using Json=nlohmann::json;

void Expect(bool valid,const std::string& message)
{
    if(!valid)throw std::runtime_error(message);
}

Json LayerTests()
{
    Json result;
    // 100 微米静止间隔。分别交换面和边的绕序，确认有向高度和回传方向一致。
    for(int mode=0;mode<4;++mode)
    {
        VansClothPreparedMesh mesh;
        const bool vf=mode<2;
        if(vf)
        {
            mesh.cookParticles={{0,0,.0001f,1},{-1,-1,0,0},{1,-1,0,0},{0,1,0,0}};
            mesh.originalTriangles={1,2,3};mesh.pinnedParticles={1,2,3};
        }
        else
        {
            mesh.cookParticles={{-1,0,.0001f,1},{1,0,.0001f,1},{0,-1,0,0},{0,1,0,0},
                {0,0,1,0},{0,0,-1,0}};
            mesh.originalTriangles={0,1,4,2,3,5};mesh.pinnedParticles={2,3,4,5};
        }
        if(mode%2)std::swap(mesh.originalTriangles[0],mesh.originalTriangles[1]);
        mesh.hasSurfaceSkinning=true;mesh.particleTriangles=mesh.originalTriangles;
        Points x;x.Resize(mesh.cookParticles.size());
        std::vector<float> inverse;
        for(Index p=0;p<mesh.cookParticles.size();++p)
        {
            auto point=mesh.cookParticles[p];
            mesh.originalToParticle.push_back(p);mesh.restLocalVertices.emplace_back(point);
            mesh.surfaceEmbeddings.push_back({{p,p,p}});
            inverse.push_back(point.w);
            if(point.w>0)point.z=-.0001f;
            x.Set(p,glm::vec3(point));
        }
        VansClothTopology t;std::string error;
        Expect(VansBuildClothTopology(mesh,t,error),error);
        auto initial=x;
        for(auto p:t.freePoints)initial.Set(p,glm::vec3(mesh.cookParticles[p]));
        Collision contacts;
        contacts.PrepareFolds(mesh,t,inverse,.002f);
        VansClothSettings settings;settings.selfCollisionDistance=.002f;
        VansClothDiagnostics d;
        Expect(contacts.Resolve(mesh,t,settings,inverse,{},initial,x,1.f/120,d,error),error);
        for(auto p:mesh.pinnedParticles)
            Expect(x.Get(p)==glm::vec3(mesh.cookParticles[p]),"Layer projection moved pin");
        const auto gap=vf?x.Get(0).z:(x.Get(0).z+x.Get(1).z)*.5f;
        Expect(std::abs(gap-.000095f)<1.e-8f,"Layer support allowed side reversal");
        result.push_back({{"pointFace",vf},{"reversed",mode%2!=0},{"gapMeters",gap}});
    }
    return result;
}

// 单岛薄层和接触重查的短夹具。64 点触发位表，额外固定点在查询域以外。
Json SurfaceTests()
{
    VansClothPreparedMesh mesh;
    mesh.hasSurfaceSkinning=true;
    mesh.cookParticles={{0,0,.06f,1},{-.1f,-.1f,0,0},{.1f,-.1f,0,0},{0,.1f,0,0}};
    for(int i=4;i<64;++i)mesh.cookParticles.emplace_back(float(i),2,0,0);
    mesh.particleTriangles={1,2,3,0,2,1};
    std::vector<float> w(64);w[0]=1;
    VansClothTopology topology;topology.freePoints={0};
    Collision solver;
    VansClothSettings s;s.selfCollisionDistance=.01f;
    std::string error;VansClothDiagnostics d;
    Points before;before.Resize(64);
    for(Index p=0;p<w.size();++p)before.Set(p,glm::vec3(mesh.cookParticles[p]));
    auto x=before;
    auto step=[&](){Expect(solver.Resolve(mesh,topology,s,w,{},before,x,1.f/120,d,error),error);};
    for(int reversed=0;reversed<2;++reversed)
    {
        std::swap(mesh.particleTriangles[0],mesh.particleTriangles[2]);
        solver.PrepareFolds(mesh,topology,w,s.selfCollisionDistance);
        Expect(solver.layers.size()==1 && solver.excluded.size()==1,"Missing local layer or rest mask");
        x=before;x.z[0]=.004f;step();
        Expect(std::abs(x.z[0]-.01f)<1.e-7f,"Opposing layer failed compression");
        for(Index p=1;p<w.size();++p)Expect(x.Get(p)==before.Get(p),"Layer guard moved pin");
        const auto bytes=solver.Bytes();
        x=before;x.z[0]=.08f;step();
        Expect(x.z[0]==.08f && solver.Bytes()==bytes,"Layer guard attracted free point or grew scratch");
    }
    solver.PrepareFolds(mesh,topology,w,0);
    Expect(solver.layers.empty() && solver.folds.empty() && solver.excluded.empty(),
        "Disabled self contact retained active constraints");
    // 粒子 1 先受固定点 2 挤压。粒子 0 的原包围盒在初始接触范围之外。
    // 重查需要从较大编号的可动点出发，且不能把两个可动点的修正相互覆盖。
    mesh.particleTriangles.clear();
    topology.freePoints={0,1};w[1]=1;
    mesh.cookParticles[0]={.035f,0,0,1};mesh.cookParticles[1]={.015f,0,0,1};
    mesh.cookParticles[2]={0,0,0,0};
    for(Index i=0;i<3;++i)before.Set(i,glm::vec3(mesh.cookParticles[i]));
    solver.PrepareFolds(mesh,topology,w,s.selfCollisionDistance);
    x=before;x.x[0]=.018f;x.x[1]=.006f;step();
    Expect(x.x[1]>=.00998f && x.x[0]-x.x[1]>=.00998f && x.x[2]==0,"Correction missed new neighbor");
    return {{"contact",x.x[1]},{"separation",x.x[0]-x.x[1]},{"winding",2}};
}

Json ContactTests()
{
    // 自碰撞必须能识别面心与边中段，四个端点之间从未进入粒子接触半径。
    VansClothPreparedMesh m;m.cookParticles={{0,0,.7f,1},{-1,-1,0,0},{1,-1,0,0},{0,1,0,0}};
    m.particleTriangles={1,2,3};
    m.pinnedParticles={1,2,3};
    VansClothTopology t;
    std::string error;
    Expect(VansBuildClothTopology(m,t,error),error);
    Points a,b;a.Resize(4);
    for(Index i=0;i<4;++i)a.Set(i,glm::vec3(m.cookParticles[i]));
    b=a;b.Set(0,{0,0,-.7f});
    Collision test;
    VansClothDiagnostics d;
    VansClothSettings settings;settings.selfCollisionDistance=.002f;
    auto solve=[&](const std::vector<float>& w){
        Expect(test.Resolve(m,t,settings,w,{},a,b,1.f/120,d,error),error);
    };
    solve({1,0,0,0});
    Expect(b.Get(0).z>=.00199f && b.Get(1)==a.Get(1) && b.Get(2)==a.Get(2) && b.Get(3)==a.Get(3),
        "Moving vertex crossed a fixed face");
    const auto vf=b.Get(0).z;
    m.particleTriangles.clear();m.cookParticles={{-1,0,0,1},{1,0,0,1},{0,-1,.5f,1},{0,1,.5f,1}};
    t.edges={{0,1,2},{2,3,2}};t.freePoints={0,1,2,3};
    VansBuildClothComponents(m,t);test={};
    for(Index i=0;i<4;++i)a.Set(i,glm::vec3(m.cookParticles[i]));
    b=a;b.Set(2,{0,-1,-.5f});b.Set(3,{0,1,-.5f});
    solve({1,1,1,1});
    const auto ee=b.Get(2).z-b.Get(0).z;
    Expect(ee>.00199f && std::abs(b.Get(0).z+b.Get(2).z+.5f)<1.e-6f,
        "Moving edge crossed or failed two-sided conservation");
    settings.selfCollisionDistance=0;settings.thickness=.003f;
    t.edges.clear();t.freePoints={0};a.Set(0,{0,0,1});b=a;b.Set(0,{0,0,-1});
    test.from={{0,0,0,.1f}};test.to=test.from;solve({1,0,0,0});
    const float external=b.Get(0).z;
    Expect(std::abs(external-.103f)<1.e-6f,"Sphere collision tunneled at high speed");
    a.Set(0,{0,0,.103f});b=a;b.Set(0,{.001f,0,.08f});solve({1,0,0,0});
    Expect(std::abs(b.Get(0).x)<1.e-6f,"Resting contact failed static friction");
    return {{"vf",vf},{"ee",ee},{"sphere",external},{"slip",b.Get(0).x},
        {"pairs",d.candidatePairs},{"sweeps",d.continuousTests}};
}

void ColoredMaterialTests()
{
    // 17 个不共用可写点的非正交面。每轮更换质量和时间步，覆盖满组、尾组与单项刚度。
    VansClothPreparedMesh mesh;
    std::string error;
    Points rest;
    std::vector<float> w;
    for(Index i=0;i<17;++i)
    {
        const auto a=Index(w.size());
        for(auto v:{glm::vec3(0),glm::vec3(.7f,.08f,.1f),glm::vec3(.2f,.8f,.15f)})
        {
            const float mass=(w.size()+2)%5?float(w.size()+3)*.35f:0;
            if(mass==0)mesh.pinnedParticles.push_back(Index(w.size()));
            w.push_back(mass);
            mesh.cookParticles.emplace_back(v+glm::vec3(i*1.3f,0,0),mass);
        }
        mesh.particleTriangles.insert(mesh.particleTriangles.end(),{a,a+1,a+2});
    }
    VansClothTopology t;
    Expect(VansBuildClothTopology(mesh,t,error),error);
    Expect(t.strainBatches.size()==2 && t.strainBatches[1]==17,"Wrong membrane color groups");
    for(Index j=0;j<17;++j)
    {
        const auto p=Index(w.size());
        mesh.cookParticles.emplace_back(j*1.3f+.4f,-.81f,.2f,1);
        w.push_back(1);
        t.bends.push_back({{3*j,3*j+1,3*j+2,p},j%2?3.11f:-3.1f,.83f});
    }
    t.bendBatches={0,17};
    rest.Resize(w.size());
    for(Index i=0;i<w.size();++i)rest.Set(i,glm::vec3(mesh.cookParticles[i]));
    MaterialState plain,packed;
    packed.useSimd=GetClothComputeSelection().simd;
    for(int round=0;round<5;++round)
    {
        VansClothSettings s;
        s.stretchStiffness=round==3?0:.95f;s.shearStiffness=round==4?0:.72f;
        auto a=rest;
        for(Index i=0;i<w.size();++i)if(w[i])
        {
            w[i]*=.97f;
            a.Add(i,{.015f*float(i%9),-.024f*float(i%5),.01f*float(i%11)});
        }
        auto b=a;
        for(auto state:{&plain,&packed})state->Begin(t,s,1.f/(60u<<round));
        for(int k=0;k<4;++k)
        {
            const auto* previous=round%2?&rest:nullptr;
            Expect(plain.Sweep(t,w,a,error,previous),error);
            Expect(packed.Sweep(t,w,b,error,previous),error);
            Expect(a.x==b.x && a.y==b.y && a.z==b.z && plain.membrane==packed.membrane &&
                plain.bending==packed.bending,"Batched material changed the solution or the multipliers");
        }
    }
}

void LocalSweepTests()
{
    // 一条连续轨迹上，单个固定面先停后移动；每步与从空工作区穷举的解析结果比较。
    VansClothPreparedMesh m;
    m.cookParticles={{0,0,.007f,1},{-.5f,-.5f,0,0},{.5f,-.5f,0,0},{0,.5f,0,0}};
    m.particleTriangles={1,2,3};m.pinnedParticles={1,2,3};
    VansClothTopology t;
    std::string error;
    Expect(VansBuildClothTopology(m,t,error),error);
    Collision c;
    VansClothSettings settings;settings.selfCollisionDistance=.002f;
    const std::vector<float> w={1,0,0,0};
    Points a;a.Resize(4);
    for(Index j=0;j<4;++j)a.Set(j,glm::vec3(m.cookParticles[j]));
    VansClothDiagnostics d;
    for(Index frame=0;frame<100;++frame)
    {
        auto b=a;
        const float lift=frame<28?0.f:.0001f*(frame-28);
        for(Index p=1;p<=3;++p)b.z[p]=lift;
        b.z[0]-=.00005f;
        const auto expected=std::max(b.z[0],lift+settings.selfCollisionDistance);
        auto brute=b;
        Collision fresh;
        Expect(fresh.Resolve(m,t,settings,w,{},a,brute,1.f/120,d,error),error);
        Expect(c.Resolve(m,t,settings,w,{},a,b,1.f/120,d,error),error);
        Expect(std::abs(b.z[0]-expected)<1.e-8f && b.z==brute.z,"Local displacement certificate missed a moving face");
        a=b;
    }
}

void SharedFeatureTests()
{
    // 同一颗粒穿过相邻三角形的公共边。反向列出第二个面的端点也只能产生一份响应。
    const auto simulate=[](bool both){
        VansClothPreparedMesh m;
        m.cookParticles={{0,0,.5f,1},{-1,0,0,0},{1,0,0,0},{0,1,0,0},{0,-1,0,0}};
        m.pinnedParticles={1,2,3,4};
        m.particleTriangles={1,2,3};
        if(both)m.particleTriangles.insert(m.particleTriangles.end(),{2,1,4});
        VansClothTopology t;
        std::string error;
        Expect(VansBuildClothTopology(m,t,error),error);
        Points a,b;a.Resize(5);
        for(Index p=0;p<5;++p)a.Set(p,glm::vec3(m.cookParticles[p]));
        b=a;b.Set(0,{0,0,-.5f});
        VansClothDiagnostics d;VansClothSettings settings;settings.selfCollisionDistance=.002f;
        Collision c;
        Expect(c.Resolve(m,t,settings,{1,0,0,0,0},{},a,b,1.f/120,d,error),error);
        Expect(d.contacts==1 && b.Get(0).z>=.00199f,"Shared edge applied duplicate or missing contact");
        return b.Get(0);
    };
    Expect(simulate(false)==simulate(true),"Shared feature changed the projected point");
}

Json RecheckTests()
{
    // 三个自由点按顺序碰撞。最右边的点原来在中间点的查询区之外。
    VansClothPreparedMesh mesh;
    mesh.cookParticles={{-.06f,0,0,1},{0,0,0,1},{.021f,0,0,1}};
    VansClothTopology top;top.freePoints={0,1,2};
    Points from,to;from.Resize(3);
    for(Index i=0;i<3;++i)from.Set(i,glm::vec3(mesh.cookParticles[i]));
    to=from;to.Set(0,{.04f,0,0});
    Collision collision;
    VansClothSettings s;s.selfCollisionDistance=.01f;
    VansClothDiagnostics d;
    std::string error;
    Expect(collision.Resolve(mesh,top,s,{1,1,1},{},from,to,1.f/120,d,error),error);
    const auto left=to.Get(1).x-to.Get(0).x,right=to.Get(2).x-to.Get(1).x;
    Expect(std::min(left,right)>=.00999f && std::abs(to.Get(0).x+to.Get(1).x+to.Get(2).x-.061f)<1.e-6,
        "Contact correction missed a second layer or changed momentum");
    // 一个自由点和独立运动的固定面，依次扫过面心。重复测试邻域内和跨格两种情况。
    unsigned checked=0;
    mesh.cookParticles={{0,0,.2f,1},{-1,-1,0,0},{1,-1,0,0},{0,1,0,0}};
    mesh.particleTriangles={1,2,3};mesh.pinnedParticles={1,2,3};
    Expect(VansBuildClothTopology(mesh,top,error),error);
    collision={};
    from.Resize(4);
    for(Index i=0;i<4;++i)from.Set(i,glm::vec3(mesh.cookParticles[i]));
    for(unsigned trial=0;trial<128;++trial)
    {
        const float x=.09f*float(int(trial%7)-3),travel=trial%4?.201f:32.f;
        from.Set(0,{x,.1f,.2f});to=from;
        for(Index i=1;i<=3;++i)to.Add(i,{0,0,travel});
        Expect(collision.Resolve(mesh,top,s,{1,0,0,0},{},from,to,1.f/120,d,error),error);
        Expect(std::abs(to.Get(0).z-travel-.01f)<1.e-5f,"Moving pin face missed a swept contact");
        for(Index i=1;i<=3;++i)Expect(to.Get(i).z==travel,"A fixed face vertex moved");
        ++checked;
    }
    // 全固定窄带通过真实三角形连接时属于同一岛。断开的两条边仍须拦住中段穿越。
    const auto crossing=[&](bool joined,bool remote){
        VansClothPreparedMesh test;
        test.cookParticles={{-.1f,0,0,0},{.1f,0,0,0},{0,-.0001f,0,0},{remote?.18f:0.f,remote?.0002f:.3f,.1f,1}};
        VansClothTopology strip;
        if(joined)
        {
            test.hasSurfaceSkinning=true;
            test.particleTriangles={0,1,2,0,2,3};test.pinnedParticles={0,1,2};
            Expect(VansBuildClothTopology(test,strip,error) && strip.component.empty(),"Connected pin strip split into islands");
        }
        else
        {
            strip.freePoints={3};strip.edges={{0,1,.2f},{2,3,remote?.206f:.316f}};
            VansBuildClothComponents(test,strip);
        }
        Points old;old.Resize(4);
        for(Index i=0;i<4;++i)old.Set(i,glm::vec3(test.cookParticles[i]));
        auto next=old;
        auto target=old.Get(3);target.z=-target.z;next.Set(3,target);
        Collision pass;
        VansClothDiagnostics info;
        VansClothSettings cfg;cfg.selfCollisionDistance=.003f;
        std::string why;
        const bool ok=pass.Resolve(test,strip,cfg,{0,0,0,1},{},old,next,1.f/120,info,why);
        if(joined && !remote)Expect(ok && next.Get(3)==target,"Shared pin sliver blocked rotation");
        else
        {
            // 端点可以从固定边的旁边绕过。只有四点共面时两条有限线段相交才算穿越。
            const auto end=next.Get(3);
            bool crossed=false;
            if(end.z<=0)
            {
                const auto atPlane=glm::mix(old.Get(3),end,.1f/(.1f-end.z));
                crossed=atPlane.y>=0 && std::abs(atPlane.x)*.0001f<=.1f*(atPlane.y+.0001f);
            }
            Expect(info.continuousTests && (ok?!crossed:!why.empty()),
                "Missed separate swept edge: remote="+std::to_string(remote)+
                " y="+std::to_string(end.y)+" z="+std::to_string(end.z)+
                " checks="+std::to_string(info.continuousTests)+" "+why);
        }
    };
    crossing(true,false);crossing(false,false);crossing(false,true);
    return {{"leftGap",left},{"rightGap",right},{"movingFace",checked},{"pinStripCases",3}};
}

// 同一段输入在 30/60/120 Hz 显示率下比较。只读世界发布的姿态，走正式资产准备和时钟。
Json StripTests()
{
    const auto trial=[](int hz,int width,float gravity,float wind,bool flat){
        std::vector<float> data,uv;
        std::vector<int> indices;
        std::vector<Index> pins;
        const int rows=width*3;
        const float h=.2f/width;
        for(int y=0;y<=rows;++y)for(int x=0;x<=width;++x)
        {
            const int k=y*(width+1)+x;
            data.insert(data.end(),{x*h,flat?0.f:-y*h,flat?y*h:0.f,0,0,flat?1.f:0.f,flat?0.f:1.f,0});
            uv.insert(uv.end(),{float(x)/width,float(y)/rows});
            if(!y)pins.push_back(k);
            if(x && y)indices.insert(indices.end(),{k-width-2,k-1,k,k-width-2,k,k-width-1});
        }
        VansClothMeshInput source{&data,&uv,&indices,Index(data.size()/8),16,glm::mat4(1)};
        std::string fingerprint,error;
        auto prepared=std::make_shared<VansClothPreparedMesh>();
        VansClothSettings s;s.gravityScale=gravity;
        Expect(VansClothGeometryFingerprint(source,fingerprint,error),error);
        Expect(VansPrepareClothMesh(source,fingerprint,{},pins,s,std::nullopt,*prepared,error),error);
        VansClothWorld world;
        VansClothFrameInput input;
        input.instance=world.Create(prepared,s,error);
        Expect(input.instance.IsValid(),error);
        input.pinnedWorld=prepared->pinnedLocalPositions;
        input.wind.direction={0,0,1};
        unsigned ticks=0;
        std::array<glm::vec3,4> samples{};
        for(int i=0;i<4*hz;++i)
        {
            input.wind.speedMetersPerSecond=i<hz?wind:0;
            Expect(world.BeginAdvance(1./hz,1./120,8,{input},error) && world.CompleteAdvance(error),error);
            const auto& d=*world.Diagnostics(input.instance);
            Expect(d.diagnostic.empty() && d.droppedSeconds==0 && d.maximumStrain<.25f,"Strip failed integration");
            ticks+=d.steps;
            const auto& p=*world.PresentationPositions(input.instance);
            for(std::size_t j=0;j<pins.size();++j)Expect(p[prepared->pinnedParticles[j]]==input.pinnedWorld[j],"Strip pin drift");
            if((i+1)%hz==0)
            {
                auto& tip=samples[i/hz];
                tip=glm::vec3(0);
                for(int j=0;j<=width;++j)tip+=p[p.size()-1-j]/float(width+1);
            }
        }
        Expect(ticks==480,"Strip lost ticks");
        return samples;
    };
    const auto zero=trial(60,2,0,0,true),sag=trial(60,2,1,0,true),fine=trial(60,4,1,0,true);
    Expect(glm::distance(zero.back(),glm::vec3(.1f,0,.6f))<.0001f,"Unforced strip drifted");
    Expect(sag.back().y<-.45f && fine.back().y<-.45f,"Strip did not sag under gravity");
    const auto a=trial(30,2,1,4,false),b=trial(60,2,1,4,false),c=trial(120,2,1,4,false);
    const float peak=std::max(glm::distance(a[0],b[0]),glm::distance(a[0],c[0]));
    Expect(peak<1.e-5f && b[0].z>.05f && std::abs(b.back().z)<.1f*b[0].z,"Strip wind response or decay invalid");
    return {{"drop",sag.back().y},{"refined",fine.back().y},{"gravityOff",zero.back().y},
        {"windZ",b[0].z},{"releasedZ",b.back().z},{"frameRateDeviation",peak}};
}

// 远处碰撞球的移动不能按布料最短边耗尽微步预算。相同四个 tick 不受显示分组影响。
void ContactBudgetTests()
{
    std::vector<float> vertices{0,0,0,0,0,1,0,0, .0005f,0,0,0,0,1,0,0, 0,.1f,0,0,0,1,0,0};
    std::vector<float> uv{0,0,1,0,0,1};
    std::vector<int> indices{0,1,2};
    VansClothMeshInput source{&vertices,&uv,&indices,3,16,glm::mat4(1)};
    std::string fingerprint,error;
    auto mesh=std::make_shared<VansClothPreparedMesh>();
    VansClothSettings s;s.gravityScale=s.dragCoefficient=s.liftCoefficient=0;
    Expect(VansClothGeometryFingerprint(source,fingerprint,error),error);
    Expect(VansPrepareClothMesh(source,fingerprint,{},{0},s,std::nullopt,*mesh,error),error);
    for(int frames:{1,4})
    {
        VansClothWorld world;
        VansClothFrameInput input;input.instance=world.Create(mesh,s,error);
        input.pinnedWorld=mesh->pinnedLocalPositions;input.spheresWorld={{10,0,0,.1f}};
        unsigned count=0;
        for(int i=0;i<frames;++i)
        {
            Expect(world.BeginAdvance(1./(30*frames),1./120,8,{input},error) && world.CompleteAdvance(error),error);
            count+=world.Diagnostics(input.instance)->microsteps;
        }
        Expect(count==7,"Display grouping changed the first four contact ticks: "+std::to_string(count));
        input.spheresWorld[0].x+=.3f;
        Expect(world.BeginAdvance(1./120,1./120,8,{input},error) && world.CompleteAdvance(error),error);
        const auto& d=*world.Diagnostics(input.instance);
        Expect(d.microsteps==1 && d.state==VansClothInstanceState::Active && !d.contacts,
            "Remote collider changed integration budget: "+d.diagnostic);
    }
}

void TaperedCapsuleTests()
{
    // 胶囊轴上任一点对应一个球。独立地在轴上做一维凸搜索，
    // 以点到三角形或线段的距离核对变半径胶囊的解析极小值。
    std::uint32_t state=75971;
    const auto sample=[&](){state=state*1664525u+1013904223u;return double(state>>8)/8388608.-1.;};
    for(int count:{2,3})for(int i=0;i<1024;++i)
    {
        Features x{};
        for(auto& v:x)v={sample(),sample(),sample(),0};
        x[count].w=.3+.25*sample();x[count+1].w=.3+.25*sample();
        if(i%7==0)x[count+1].w=x[count].w;
        if(i%11==0)x[count+1]=x[count];
        if(i%17==0)x[1]=x[0];
        const auto gap=[&](double s){
            const auto sphere=glm::mix(x[count],x[count+1],s);
            Features query{};
            if(count==3)
            {
                query[0]=sphere;query[1]=x[0];query[2]=x[1];query[3]=x[2];
                return Closest(Pair::PointFace,query,sphere.w).gap;
            }
            query[0]=query[1]=sphere;query[2]=x[0];query[3]=x[1];
            return Closest(Pair::EdgeEdge,query,sphere.w).gap;
        };
        double lo=0,hi=1;
        for(int k=0;k<72;++k)
        {
            const double u=lo+(hi-lo)/3,v=hi-(hi-lo)/3;
            if(gap(u)<gap(v))hi=v;else lo=u;
        }
        const auto actual=Closest(count==3?Pair::FaceCapsule:Pair::EdgeCapsule,x,0);
        Expect(std::abs(actual.gap-gap((lo+hi)*.5))<1.e-9,"Tapered capsule closest distance mismatch");
    }
    // 初始恰好接触的端球离开，另一端球在本步内接替接触。两种胶囊朝向都必须拦住。
    for(bool reverse:{false,true})
    {
        constexpr float u=1.f/128;
        VansClothPreparedMesh mesh;
        mesh.cookParticles={{0,0,0,1},{0,1,0,0},{0,0,1,0}};
        mesh.particleTriangles={0,1,2};mesh.pinnedParticles={1,2};
        VansClothTopology topology;
        std::string error;
        Expect(VansBuildClothTopology(mesh,topology,error),error);
        Points before;before.Resize(3);
        for(Index i=0;i<3;++i)before.Set(i,glm::vec3(mesh.cookParticles[i]));
        auto predicted=before;
        VansClothSettings settings;settings.thickness=u;
        VansClothDiagnostics d;
        Collision c;
        c.from={{4*u,0,0,3*u},{5*u,0,0,3*u}};
        c.to={{5*u,0,0,3*u},{3*u,-u,0,3*u}};
        const Index a=reverse?1:0;
        Expect(c.Resolve(mesh,topology,settings,{1,0,0},{a,1-a},before,predicted,1.f/120,d,error),error);
        Expect(glm::distance(predicted.Get(0),glm::vec3(c.to[1]))>=4*u-1.e-5f &&
            predicted.Get(1)==before.Get(1) && predicted.Get(2)==before.Get(2),
            "Separating capsule support masked a second contact");
    }
    // 顶点和相邻边、面命中同一球的同一支撑，只提交一次冲量。
    {
        VansClothPreparedMesh mesh;
        mesh.cookParticles={{0,0,0,1},{-.5f,1,0,0},{-.5f,0,1,0}};
        mesh.particleTriangles={0,1,2};mesh.pinnedParticles={1,2};
        VansClothTopology topology;
        std::string error;
        Expect(VansBuildClothTopology(mesh,topology,error),error);
        Points before;before.Resize(3);
        for(Index i=0;i<3;++i)before.Set(i,glm::vec3(mesh.cookParticles[i]));
        auto predicted=before;
        VansClothSettings settings;settings.thickness=.03125f;
        VansClothDiagnostics d;
        Collision c;
        c.from={{.125f,0,0,.03125f}};c.to={{.03125f,0,0,.03125f}};
        Expect(c.Resolve(mesh,topology,settings,{1,0,0},{},before,predicted,1.f/120,d,error),error);
        Expect(d.contacts==1 && predicted.Get(0).x==-.03125f,"Duplicated external vertex response: "+std::to_string(d.contacts)+" x="+std::to_string(predicted.Get(0).x));
    }
    // 两个端球与所有粒子都错开，只有整条边或三角形内部穿过。
    for(Index count:{2u,3u})
    {
        VansClothPreparedMesh mesh;
        VansClothTopology topology;
        Points before;before.Resize(count);
        before.Set(0,{-1,count==2?0.f:-1.f,0});before.Set(1,{1,count==2?0.f:-1.f,0});
        if(count==2)topology.edges.push_back({0,1,2});
        else
        {
            before.Set(2,{0,2,0});
            topology.strains.emplace_back();
            topology.strains.back().points={0,1,2};
        }
        for(Index j=0;j<count;++j)topology.freePoints.push_back(j);
        auto predicted=before;
        VansClothSettings settings;
        VansClothDiagnostics d;
        Collision c;
        c.from={{0,0,.5f,.02f},{0,0,.8f,.06f}};
        c.to={{0,0,-.1f,.04f},{0,0,.2f,.07f}};
        std::string error;
        Expect(c.Resolve(mesh,topology,settings,std::vector<float>(count,1.f),{0,1},
            before,predicted,1.f/120,d,error),error);
        Expect(d.contacts>0 && d.continuousTests>0 && predicted.Get(0).z<-.14f,
            "Particle bound discarded an interior capsule crossing");
    }
}

Json LatticeTests()
{
    VansClothPreparedMesh mesh;
    VansClothTopology topology;
    constexpr Index count=64;
    std::vector<float> inverse;
    for(Index i=0;i<count;++i)
    {
        const Index j=i*4;
        const glm::vec3 base{float(i%8),float(i/8),0};
        const auto add=[&](float x,float y,float z,float w){
            const Index p=Index(inverse.size());
            mesh.cookParticles.emplace_back(base+glm::vec3(x,y,z),w);
            inverse.push_back(w);
            if(w)topology.freePoints.push_back(p);
        };
        if(i%2)
        {
            add(-.22f,0,.3f,1);add(.22f,0,.3f,1);
            add(0,-.23f,0,0);add(0,.23f,0,0);
            topology.edges.push_back({j,j+1,.44f});topology.edges.push_back({j+2,j+3,.46f});
        }
        else
        {
            add(0,0,.3f,1);add(-.2f,-.2f,0,0);add(.2f,-.2f,0,0);add(0,.2f,0,0);
            mesh.particleTriangles.insert(mesh.particleTriangles.end(),{j+1,j+2,j+3});
            for(Index k=0;k<3;++k)topology.edges.push_back({j+1+k,j+1+(k+1)%3,.45f});
        }
    }
    Collision collision;
    VansBuildClothComponents(mesh,topology);
    collision.entries.reserve(1);collision.active.reserve(1);
    VansClothSettings s;
    VansClothDiagnostics d;
    mesh.surfaceEnvelope=.002f;
    Points a,b;a.Resize(count*4);b.Resize(count*4);
    std::string error;
    unsigned hits=0,misses=0;
    float worst=0;
    for(unsigned frame=0;frame<128;++frame)
    {
        s.selfCollisionDistance=frame<64?.004f:.007f;
        const auto target=s.selfCollisionDistance+2*mesh.surfaceEnvelope;
        std::array<float,count> expected;
        for(Index i=0;i<count;++i)
        {
            const int step=int((i*37+frame*5)%23)-11;
            const float z=frame%19==0 && i==9?-120.f:target+.0002f*step;
            const float move=.0001f*float(i%3);
            expected[i]=std::max(z,target)+move;
            if(z<target)++hits;else ++misses;
            for(Index k=4*i;k<4*i+4;++k)
            {
                const auto rest=glm::vec3(mesh.cookParticles[k]);
                a.Set(k,{rest.x,rest.y,inverse[k]>0?target+.001f:0.f});
                b.Set(k,{rest.x,rest.y,(inverse[k]>0?z:0.f)+move});
            }
        }
        Expect(collision.Resolve(mesh,topology,s,inverse,{},a,b,1.f/120,d,error),error);
        for(Index k=0;k<4*count;++k)
        {
            const auto point=b.Get(k);
            const auto goal=inverse[k]>0?expected[k/4]:.0001f*float((k/4)%3);
            worst=std::max(worst,std::abs(point.z-goal));
            Expect(std::abs(point.z-goal)<=1.e-5f,"Independent grid contact test disagrees at "+
                std::to_string(frame)+" / "+std::to_string(k)+" z="+std::to_string(point.z)+" expected="+std::to_string(goal));
        }
    }
    return {{"hits",hits},{"clearOrTouching",misses},{"worstErrorMeters",worst},
        {"candidates",d.candidatePairs},{"sweeps",d.continuousTests}};
}

Json MaterialTests()
{
    VansClothPreparedMesh mesh;
    mesh.cookParticles={{0,0,0,0},{1,0,0,0},{0,1,0,6},{1,-1,0,6}};
    mesh.particleTriangles={0,1,2,1,0,3};
    mesh.pinnedParticles={0,1};
    VansClothTopology topology;
    std::string error;
    Expect(VansBuildClothTopology(mesh,topology,error),error);
    Expect(topology.bends.size()==1 && topology.strains.size()==2 && topology.tethers.size()==2,"Hinge or tethers missing");
    const std::vector<float> w{0,0,6,6};
    Points p;p.Resize(4);
    MaterialState state;
    auto reset=[&](){for(Index i=0;i<4;++i)p.Set(i,glm::vec3(mesh.cookParticles[i]));};
    auto sweep=[&](VansClothSettings s,int count){
        state.Begin(topology,s,1.f/120);
        for(int i=0;i<count;++i)Expect(state.Sweep(topology,w,p,error),error);
    };
    VansClothSettings s;
    reset();
    const auto m=glm::translate(glm::mat4(1),glm::vec3(.5f,3,-2))*
        glm::rotate(glm::mat4(1),.71f,glm::normalize(glm::vec3(3,1,2)));
    for(Index i=0;i<4;++i)p.Set(i,glm::vec3(m*glm::vec4(p.Get(i),1)));
    auto rigid=p;sweep(s,8);float peak=0;
    for(Index i=0;i<4;++i)peak=std::max(peak,glm::distance(p.Get(i),rigid.Get(i)));
    Expect(peak<1.e-6f,"Material is not rotation invariant");
    reset();p.Set(2,{.2f,1.3f,0});
    s.stretchStiffness=s.bendStiffness=s.shearStiffness=0;sweep(s,4);
    Expect(p.Get(2)==glm::vec3(.2f,1.3f,0),"Zero material stiffness applied a force");
    s.stretchStiffness=1;s.shearStiffness=1;sweep(s,4);
    const auto stretch=p.Get(2);
    // 两点固定的直角三角形，独立消去不动边，双精度求解剩余两式。
    double x=.2,y=1.3,l=0,t=0;
    const auto k=std::sqrt(.5);
    for(int iter=0;iter<4;++iter)
    {
        const double a=6*(x*x+y*y)+1.2,b=k*6*x,c=3+2.4;
        const double r=.5*(1-x*x-y*y)-1.2*l,q=-k*x-2.4*t;
        const double dl=(c*r-b*q)/(a*c-b*b),dt=(a*q-b*r)/(a*c-b*b);
        x+=6*(x*dl+k*dt);y+=6*y*dl;l+=dl;t+=dt;
    }
    Expect(std::abs(stretch.x-x)<1.e-6 && std::abs(stretch.y-y)<1.e-6 && stretch.y<1.06f,
        "Block solve disagrees with the reduced 2x2 reference");
    Expect(p.Get(0)==glm::vec3(0) && p.Get(1)==glm::vec3(1,0,0),"Fixed vertices moved");
    reset();p.Set(2,{0,1.3f,0});s.stretchStiffness=.2f;sweep(s,4);
    Expect(p.Get(2).y>stretch.y,"Lower stiffness increased resistance");
    reset();p.Set(2,{0,1.3f,0});LimitTethers(topology,p);
    Expect(std::abs(p.Get(2).y-1.01f)<1.e-6f,"Tether failed");
    p.Set(2,{0,.7f,0});LimitTethers(topology,p);
    Expect(p.Get(2).y==.7f,"Slack tether pushed particle");
    reset();s.bendStiffness=1;s.stretchStiffness=s.shearStiffness=0;
    p.Set(2,{0,1,.3f});sweep(s,2);
    Expect(p.Get(2).z<.3f && p.Get(3).z<0,"Signed bending does not restore both sides");
    reset();p.Set(2,p.Get(0));state.Begin(topology,s,1.f/120);
    Expect(!state.Sweep(topology,w,p,error) && !error.empty(),"Collapsed hinge silently accepted");
    mesh.cookParticles[2].z=.4f;
    Expect(VansBuildClothTopology(mesh,topology,error),error);reset();sweep({},4);
    Expect(std::abs(p.Get(2).z-.4f)<1.e-6f,"Rest crease drift");
    return {{"rigidErrorMeters",peak},{"stretchAfter",stretch.y},{"shearAfter",stretch.x},
            {"creaseZ",p.Get(2).z},{"degenerateRejected",true}};
}
}

bool TestClothKernel(const std::string& output,const std::string& cases)
{
    try
    {
        auto dir=std::filesystem::path(output);
        Expect(std::filesystem::create_directories(dir),"Use a fresh kernel output directory");
        using namespace VansEngine;
        const auto selected=GetClothComputeSelection();
        Expect(!SelectCompute(ClothComputeMode::Auto,false).simd,"Missing hardware accepted");
        SetClothComputeMode(ClothComputeMode::Scalar);
        Expect(!GetClothComputeSelection().simd,"Scalar request did not disable SIMD");
        TaperedCapsuleTests();
        const auto scalar=LatticeTests();
        const auto surface=SurfaceTests();
        SetClothComputeMode(ClothComputeMode::Auto);
        Expect(GetClothComputeSelection().simd==selected.compiled,"Unexpected Auto selection");
        const auto automatic=LatticeTests();
        Expect(surface==SurfaceTests(),"Scalar and Auto layer response differ");
        std::ofstream(dir/"local-surface.json")<<surface.dump(2)<<'\n';
        Expect(scalar==automatic,"Scalar and Auto contact results differ");
        SetClothComputeMode(selected.mode);
        std::ofstream(dir/"compute.json")<<Json{{"kernel",selected.kernel},{"reason",selected.reason},
            {"compiled",selected.compiled},{"latticeMatched",true}}.dump(2)<<'\n';
        std::ofstream(dir/"layers.json")<<LayerTests().dump(2)<<'\n';
        // 完整落在水平三角形投影内的竖片，最短平移正好为 1 mm。
        {
            ClothTraceAudit::Triangle base,blade;
            base.Set({{0,0,0},{2,0,0},{0,2,0}},{0,1,2});
            blade.Set({{.5,.4,-.1},{.5,.6,-.1},{.5,.5,.001}},{0,1,2});
            Expect(base.Intersect(blade)>0 && std::abs(base.SeparationMm(blade)-1.)<1.e-10 &&
                std::abs(blade.SeparationMm(base)-1.)<1.e-10,"Asymmetric triangle depth diagnostic");
        }
        const auto material=MaterialTests();
        std::ofstream(dir/"material.json")<<material.dump(2)<<'\n';
        std::cout<<"CLOTH_MATERIAL_PASS "<<material.dump()<<'\n';
        ContactBudgetTests();
        const auto strip=StripTests();
        std::ofstream(dir/"strip.json")<<strip.dump(2)<<'\n';
        std::cout<<"CLOTH_STRIP_PASS "<<strip.dump()<<'\n';
        const auto lattice=LatticeTests();
        std::ofstream(dir/"lattice.json")<<lattice.dump(2)<<'\n';
        std::cout<<"CLOTH_LATTICE_PASS "<<lattice.dump()<<'\n';
        ColoredMaterialTests();LocalSweepTests();SharedFeatureTests();
        const auto protection=RecheckTests();
        std::ofstream(dir/"protection.json")<<protection.dump(2)<<'\n';
        std::cout<<"CLOTH_PROTECTION_PASS "<<protection.dump()<<'\n';
        const auto contact=ContactTests();
        std::ofstream(dir/"contacts.json")<<contact.dump(2)<<'\n';
        std::cout<<"CLOTH_CONTACT_PASS "<<contact.dump()<<'\n';
        if(!cases.empty())
        {
            Json inputs;std::ifstream(cases)>>inputs;
            if(inputs.contains("surfaceAudit"))
            {
                const auto audit=ClothTraceAudit::Audit(inputs.at("surfaceAudit"),dir);
                if(!(std::ofstream(dir/"intersections.json")<<audit.dump(2)<<'\n'))
                    throw std::runtime_error("Could not save surface audit");
                return true;
            }
            Json observed=Json::object();
            for(const auto& row:inputs.at("cases"))
            {
                const auto id=row.at("id").get<std::string>(),kind=row.at("kind").get<std::string>();
                const auto pair=kind=="VF"?Pair::PointFace:kind=="EE"?Pair::EdgeEdge:Pair::PointCapsule;
                const auto features=[](const Json& points){
                    Features result{};
                    for(auto& p:result)p=glm::dvec4(0);
                    for(std::size_t i=0;i<points.size();++i)
                    {
                        Expect(i<result.size() && points[i].size()<=4,"Bad contact fixture");
                        for(int j=0;j<int(points[i].size());++j)result[i][j]=points[i][j];
                    }
                    return result;
                };
                Impact impact;
                const auto hit=Sweep(pair,features(row.at("start")),features(row.at("end")),row.at("distance"),impact);
                Expect(hit!=SweepResult::Indeterminate,"Unresolved contact "+id);
                observed[id]=nullptr;
                if(hit==SweepResult::Hit)observed[id]={{"toi",impact.time},
                    {"normal",{impact.normal.x,impact.normal.y,impact.normal.z}}};
            }
            Features start{},end{};
            for(auto& p:start)p=glm::dvec4(0);
            start[0]={-1,-1,0,0};start[1]={1,-1,0,0};start[2]={0,1,0,0};
            start[3]=start[4]=glm::dvec4(0,0,1,.1);
            end=start;end[3].z=end[4].z=-1;
            Impact hit;
            Expect(Sweep(Pair::FaceCapsule,start,end,.001,hit)==SweepResult::Hit &&
                std::abs(hit.time-.4495)<1.e-7,"Moving sphere missed the interior of a large triangle");
            start[0].y=start[1].y=end[0].y=end[1].y=0;
            start[2]=start[3];end[2]=end[3];
            Expect(Sweep(Pair::EdgeCapsule,start,end,.001,hit)==SweepResult::Hit &&
                std::abs(hit.time-.4495)<1.e-7,"Moving sphere missed edge interior");
            std::ofstream(dir/"observed.json")<<observed.dump(2)<<'\n';
            std::cout<<"CLOTH_SWEEPS_RECORDED count="<<observed.size()<<'\n';
        }
        return true;
    }
    catch(const std::exception& e){std::cerr<<"CLOTH_KERNEL_FAIL: "<<e.what()<<'\n';return false;}
}
