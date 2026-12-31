#include "VansClothMaterial.h"
#if FOREST_CLOTH_AVX2
#include "VansClothContactAvx2.h"
#endif

#include <algorithm>
#include <cmath>

namespace VansEngine::Cloth
{
namespace
{
bool Strain(const VansClothTopology::Strain& s,const std::vector<float>& w,Points& x,
    float normalCompliance,float shearCompliance,glm::vec3& lambda)
{
    constexpr float k=.7071067811865475f;
    const auto [a,b,c]=s.points;
    const auto ab=x.Get(b)-x.Get(a),ac=x.Get(c)-x.Get(a);
    const auto u=ab*s.invU,v=ab*s.skew+ac*s.invV;
    const double uu=glm::dot(u,u),uv=glm::dot(u,v),vv=glm::dot(v,v);
    const float gx[]={-s.invU,s.invU,0},gy[]={-s.skew-s.invV,s.skew,s.invV};
    double xx=0,xy=0,yy=0;
    for(unsigned i=0;i<3;++i)
    {
        const double mass=w[s.points[i]];
        xx+=mass*gx[i]*gx[i];xy+=mass*gx[i]*gy[i];yy+=mass*gy[i]*gy[i];
    }
    const double an=normalCompliance/s.area,as=shearCompliance/s.area;
    double r=lambda.x,t=lambda.y,z=lambda.z;
    if(!StrainIncrement(uu,uv,vv,xx,xy,yy,an,as,r,t,z,an>0,as>0))return false;
    const glm::vec3 dl{float(r),float(t),float(z)};
    if(!std::isfinite(dl.x)||!std::isfinite(dl.y)||!std::isfinite(dl.z))return false;
    lambda+=dl;
    const auto p=u*dl.x+v*(k*dl.z),q=v*dl.y+u*(k*dl.z);
    for(unsigned i=0;i<3;++i)
    {
        const auto j=s.points[i];
        if(w[j]>0)x.Add(j,(p*gx[i]+q*gy[i])*w[j]);
    }
    return true;
}

bool Bend(const VansClothTopology::Bend& h,const std::vector<float>& w,Points& x,float compliance,float& lambda,
    const Points* previous,float damping)
{
    const auto [a,b,c,d]=h.points;
    const auto ab=x.Get(b)-x.Get(a),ac=x.Get(c)-x.Get(a),ad=x.Get(d)-x.Get(a);
    const auto n=glm::cross(ab,ac),m=glm::cross(ad,ab);
    const float u=glm::dot(n,n),v=glm::dot(m,m),l2=glm::dot(ab,ab);
    if(!(l2>0 && u>0 && v>0))return false;
    const float length=std::sqrt(l2);
    const float angle=std::atan2(glm::dot(ab,glm::cross(n,m))/length,glm::dot(n,m));
    constexpr float pi=3.14159265358979323846f;
    float difference=angle-h.restAngle;
    if(difference>pi)difference-=2*pi;
    if(difference<-pi)difference+=2*pi;
    const auto gc=n*(-length/u),gd=m*(-length/v);
    const auto gb=-(gc*glm::dot(ac,ab)+gd*glm::dot(ad,ab))/l2,ga=-gb-gc-gd;
    const float alpha=compliance/h.scale;
    const float mass=w[a]*glm::dot(ga,ga)+w[b]*glm::dot(gb,gb)+w[c]*glm::dot(gc,gc)+w[d]*glm::dot(gd,gd);
    // XPBD 黏弹弯曲。四点共用同一角速度，整体平移、刚体旋转以及静止褶皱均不引入附加弹力。
    const float rate=previous?damping:0.f;
    float travel=0;
    if(rate>0)
        travel=glm::dot(ga,x.Get(a)-previous->Get(a))+glm::dot(gb,x.Get(b)-previous->Get(b))+
            glm::dot(gc,x.Get(c)-previous->Get(c))+glm::dot(gd,x.Get(d)-previous->Get(d));
    const float denom=(1+rate)*mass+alpha;
    if(!(denom>0) || !std::isfinite(denom))return false;
    const float dl=(-difference-alpha*lambda-rate*travel)/denom;
    lambda+=dl;
    if(w[a]>0)x.Add(a,ga*(w[a]*dl));
    if(w[b]>0)x.Add(b,gb*(w[b]*dl));
    if(w[c]>0)x.Add(c,gc*(w[c]*dl));
    if(w[d]>0)x.Add(d,gd*(w[d]*dl));
    return std::isfinite(dl);
}
}

void MaterialState::Begin(const VansClothTopology& topology,const VansClothSettings& s,float dt)
{
    if(s.stretchStiffness>0 || s.shearStiffness>0)membrane.assign(topology.strains.size(),glm::vec3(0));
    if(s.bendStiffness>0)bending.assign(topology.bends.size(),0.f);
    if(s.stretchStiffness>0)bridge.assign(topology.sourceLinks.size()+topology.transfers.size(),0.f);
    // 标准面内模量 N/m，弯曲模量 N·m。零刚度显式关闭对应的约束分量。
    const auto compliance=[dt](float stiffness,float modulus){
        if(stiffness<=0)return 0.f;
        return std::min(1.e20f,1.f/(modulus*dt*dt*stiffness*stiffness*stiffness));
    };
    stretch=compliance(s.stretchStiffness,24000);
    shear=compliance(s.shearStiffness,12000);
    bend=compliance(s.bendStiffness,.002f)*topology.bendingComplianceScale;
    bendRate=.025f*s.damping/dt;
}

bool MaterialState::Sweep(const VansClothTopology& t,const std::vector<float>& w,Points& x,std::string& error,
    const Points* previous)
{
    // 重心支撑限制与面内约束并联。代理面只承担部分应变刚度，跨面支撑仍承受完整拉力。
    const float complianceScale=t.membraneComplianceScale;
    if(stretch>0 || shear>0)
    {
        const auto normal=stretch*complianceScale,tangent=shear*complianceScale;
        Index first=0;
        for(std::size_t batch=1;first<t.strains.size();++batch)
        {
            const auto end=batch<t.strainBatches.size()?t.strainBatches[batch]:Index(t.strains.size());
#if FOREST_CLOTH_AVX2
            if(batch<t.strainBatches.size() && useSimd && normal>0 && tangent>0 && Batch::Available() && w.size()<=INT32_MAX)
            {
                const auto groups=(end-first)/Batch::Width;
                if(groups && !Batch::Strains(t.strains.data()+first,groups,w.data(),x,normal,tangent,membrane.data()+first))
                {error="Cloth ill-conditioned strain batch starting at "+std::to_string(first);return false;}
                first+=groups*Batch::Width;
            }
#endif
            for(;first<end;++first)if(!Strain(t.strains[first],w,x,normal,tangent,membrane[first]))
            {error="Cloth ill-conditioned strain block at face "+std::to_string(t.strains[first].face);return false;}
        }
    }
    if(stretch>0)for(Index i=0;i<t.sourceLinks.size();++i)
    {
        const auto& edge=t.sourceLinks[i];
        const auto a=edge.a,b=edge.b;
        const auto delta=x.Get(b)-x.Get(a);
        const float length=glm::length(delta);
        if(!(length>0))continue;
        const float dl=std::min(-bridge[i],(1.04f*edge.length-length-stretch*bridge[i])/(w[a]+w[b]+stretch));
        if(dl==0)continue;
        bridge[i]+=dl;
        const auto correction=delta*(dl/length);
        if(w[a]>0)x.Add(a,-w[a]*correction);
        if(w[b]>0)x.Add(b,w[b]*correction);
    }
    if(stretch>0)for(Index i=0;i<t.transfers.size();++i)
    {
        const auto& link=t.transfers[i];
        glm::vec3 delta(0);float mass=0;
        for(Index j=0;j<link.count;++j)
        {
            delta+=x.Get(link.points[j])*link.weights[j];
            mass+=w[link.points[j]]*link.weights[j]*link.weights[j];
        }
        const auto length=glm::length(delta);
        if(!(length>0))continue;
        auto& lambda=bridge[t.sourceLinks.size()+i];
        // 源边可随折叠缩短，只约束两组支撑点向外张开，避免引入额外抗弯刚度。
        const float dl=std::min(-lambda,(link.length-length-stretch*lambda)/(mass+stretch));
        if(dl==0)continue;
        lambda+=dl;
        const auto correction=delta*(dl/length);
        for(Index j=0;j<link.count;++j)
        {
            const auto p=link.points[j];
            if(w[p]>0)x.Add(p,correction*(w[p]*link.weights[j]));
        }
    }
    if(bend>0)
    {
        Index first=0;
        for(std::size_t batch=1;first<t.bends.size();++batch)
        {
            const auto end=batch<t.bendBatches.size()?t.bendBatches[batch]:Index(t.bends.size());
#if FOREST_CLOTH_AVX2
            if(batch<t.bendBatches.size() && useSimd && Batch::Available() && w.size()<=INT32_MAX)
            {
                const auto groups=(end-first)/Batch::BendWidth;
                if(groups && !Batch::Bends(t.bends.data()+first,groups,w.data(),x,bend,bending.data()+first,previous,bendRate))
                {error="Cloth degenerate bend group at "+std::to_string(first);return false;}
                first+=groups*Batch::BendWidth;
            }
#endif
            for(;first<end;++first)if(!Bend(t.bends[first],w,x,bend,bending[first],previous,bendRate))
            {error="Cloth degenerate bend at hinge "+std::to_string(first);return false;}
        }
    }
    return true;
}

void LimitTethers(const VansClothTopology& topology,Points& positions)
{
    for(const auto& t:topology.tethers)
    {
        const auto delta=positions.Get(t.point)-positions.Get(t.pin);
        const float bound=t.length*1.01f,d2=glm::dot(delta,delta);
        if(d2>bound*bound)positions.Set(t.point,positions.Get(t.pin)+delta*(bound/std::sqrt(d2)));
    }
}
}
