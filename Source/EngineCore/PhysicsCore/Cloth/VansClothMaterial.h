#pragma once

#include "VansClothTopology.h"

namespace VansEngine::Cloth
{
using Index=VansClothTopology::Index;

// 固定宽度无关的坐标列。集合内只写逆质量非零的点。
struct Points
{
    std::vector<float> x,y,z;
    void Resize(std::size_t n){x.resize(n);y.resize(n);z.resize(n);}
    glm::vec3 Get(Index i) const {return {x[i],y[i],z[i]};}
    void Set(Index i,glm::vec3 p){x[i]=p.x;y[i]=p.y;z[i]=p.z;}
    void Add(Index i,glm::vec3 d){x[i]+=d.x;y[i]+=d.y;z[i]+=d.z;}
};

// E=(FᵀF-I)/2。通用及四面批处理都在同一正交对称基上解三元正定系统。
// 每行禁用时用单位行，主元非法则由调用方回滚本微步。
template<class T>
bool StrainIncrement(T uu,T uv,T vv,T xx,T xy,T yy,T an,T as,T& x,T& y,T& z,
    bool tension,bool shear)
{
    const T k(.7071067811865475f);
    const T a=tension?uu*xx+an:T(1);
    const T b=tension?uv*xy:T(0);
    const T c=tension&&shear?k*(uu*xy+uv*xx):T(0);
    T d=tension?vv*yy+an:T(1);
    T e=tension&&shear?k*(vv*xy+uv*yy):T(0);
    T f=shear?T(.5)*(uu*yy+T(2)*uv*xy+vv*xx)+as:T(1);
    x=tension?T(.5)*(T(1)-uu)-an*x:T(0);
    y=tension?T(.5)*(T(1)-vv)-an*y:T(0);
    z=shear?T(-.7071067811865475f)*uv-as*z:T(0);
    if(!(a>0))return false;
    const T l=b/a,m=c/a;
    d=d-l*b;e=e-l*c;f=f-m*c;
    y=y-l*x;z=z-m*x;
    if(!(d>0))return false;
    const T n=e/d;
    f=f-n*e;
    if(!(f>0))return false;
    z=(z-n*y)/f;
    y=(y-e*z)/d;
    x=(x-b*y-c*z)/a;
    return true;
}

// 乘子只跨同一微步内的扫描累计，下一微步从零开始。
struct MaterialState
{
    std::vector<glm::vec3> membrane;
    std::vector<float> bending,bridge;
    bool useSimd=false;
    float stretch=0,shear=0,bend=0,bendRate=0;
    void Begin(const VansClothTopology& topology,const VansClothSettings& settings,float dt);
    bool Sweep(const VansClothTopology& topology,const std::vector<float>& inverseMass,
        Points& positions,std::string& error,const Points* previous=nullptr);
};

void LimitTethers(const VansClothTopology& topology,Points& positions);
}
