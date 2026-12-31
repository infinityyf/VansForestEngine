#include "VansClothContact.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace VansEngine::Cloth
{
namespace
{
using Vec=glm::dvec3;
double Dot(Vec a){return glm::dot(a,a);}
double Unit(double t){return std::clamp(t,0.,1.);}
double Segment(Vec p,Vec edge)
{
    const double l2=Dot(edge);
    return l2>0?Unit(glm::dot(p,edge)/l2):0;
}

// s 使 |p - s * axis| - s * dr 最小。投影到一条无限直线后仍可复用此式。
double Taper(Vec p,Vec axis,double dr)
{
    const auto l2=Dot(axis);
    if(l2<=dr*dr)return dr>0?1.:0.;
    const double along=glm::dot(p,axis)/l2;
    return Unit(along+dr*std::sqrt(Dot(p-axis*along)/(l2*(l2-dr*dr))));
}

Distance PointTriangle(Vec p,Vec a,Vec b,Vec c)
{
    const auto u=b-a,v=c-a,w=p-a,n=glm::cross(u,v);
    const double d=Dot(n);
    if(d>0)
    {
        const auto s=glm::dot(glm::cross(w,v),n)/d,t=glm::dot(glm::cross(u,w),n)/d;
        if(s>=0 && t>=0 && s+t<=1)return {w-u*s-v*t,{1,s+t-1,-s,-t,0}};
    }
    const double i=Segment(w,u),j=Segment(w,v),k=Segment(p-b,c-b);
    const auto x=w-u*i,y=w-v*j,z=(p-b)-(c-b)*k;
    if(Dot(x)<=std::min(Dot(y),Dot(z)))return {x,{1,i-1,-i,0,0}};
    if(Dot(y)<=Dot(z))return {y,{1,j-1,0,-j,0}};
    return {z,{1,0,k-1,-k,0}};
}

Distance Segments(Vec a,Vec b,Vec c,Vec d)
{
    const auto u=b-a,v=d-c,w=c-a,n=glm::cross(u,v);
    const double nn=Dot(n);
    double s=0,t=0;
    if(nn>0)s=Unit(glm::dot(glm::cross(w,v),n)/nn);
    if(Dot(v)>0)t=glm::dot(s*u-w,v)/Dot(v);
    if(t<0 || t>1 || nn==0)
    {
        t=Unit(t);s=Segment(w+t*v,u);
        if(nn==0)t=Segment(s*u-w,v);
    }
    return {u*s-w-v*t,{1-s,s,t-1,-t,0}};
}

// 对胶囊中心线求极小值。边的内部候选来自正交投影，端点单独检查。
// 三角形内部到平面的有符号距离线性变化，仅需额外检查穿平面处。
Distance Capsule(const Features& x,int count)
{
    const Vec a(x[count]),axis=Vec(x[count+1])-a;
    const auto r=x[count].w,dr=x[count+1].w-r;
    Distance best;best.gap=(std::numeric_limits<double>::max)();
    const auto test=[&](double s){
        const auto center=a+axis*s;
        Distance d;
        if(count==1)
        {
            d.delta=Vec(x[0])-center;
            d.weights[0]=1;
        }
        else if(count==2)
        {
            const auto u=Vec(x[1]-x[0]);
            const double t=Segment(center-Vec(x[0]),u);
            d.delta=Vec(x[0])+t*u-center;
            d.weights[0]=1-t;d.weights[1]=t;
        }
        else
        {
            auto q=PointTriangle(center,Vec(x[0]),Vec(x[1]),Vec(x[2]));
            d.delta=-q.delta;
            for(int i=0;i<3;++i)d.weights[i]=-q.weights[i+1];
        }
        d.weights[count]=s-1;d.weights[count+1]=-s;
        d.gap=glm::length(d.delta)-(r+s*dr);
        if(d.gap<best.gap)best=d;
    };
    if(Dot(axis)<=dr*dr){test(dr>0?1:0);return best;}
    if(count==1){test(Taper(Vec(x[0])-a,axis,dr));return best;}
    // 到凸特征的距离减线性半径仍为凸函数。端点导数已指向区间外时，
    // 端球就是极小点，无需分别投影三角形的三个顶点和三条边。
    test(0);
    if(-glm::dot(axis,best.delta)>=dr*glm::length(best.delta))return best;
    test(1);
    if(best.weights[count+1]==-1 && -glm::dot(axis,best.delta)<=dr*glm::length(best.delta))return best;
    // 内部候选只比较距离，最终仅对胜出的轴向参数重算完整重心坐标。
    double gap=best.gap,where=-1;
    const auto internal=[&](const Vec& delta,double s){
        const double g=glm::length(delta)-(r+s*dr);
        if(g<gap){gap=g;where=s;}
    };
    for(int i=0;i<count;++i)
    {
        const Vec p=Vec(x[i])-a,u=Vec(x[(i+1)%count])-Vec(x[i]);
        const auto s=Taper(p,axis,dr);
        if(s>0 && s<1)internal(p-s*axis,s);
        if((count==3 || i==0) && Dot(u)>0)
        {
            const auto v=u/Dot(u);
            const double a0=glm::dot(v,p),a1=glm::dot(v,axis);
            const double m=Taper(p-u*a0,axis-u*a1,dr),t=m*a1-a0;
            if(m>0 && m<1 && t>0 && t<1)internal(p+t*u-m*axis,m);
        }
    }
    if(where>0)test(where);
    if(count==3)
    {
        const auto n=glm::cross(Vec(x[1]-x[0]),Vec(x[2]-x[0]));
        const double den=glm::dot(axis,n);
        if(den!=0)
        {
            const double z=glm::dot(Vec(x[0])-a,n)/den;
            if(z>0 && z<1)test(z);
        }
    }
    return best;
}
}

Distance Closest(Pair pair,const Features& x,double target)
{
    Distance d;
    if(pair==Pair::PointFace || pair==Pair::EdgeEdge)
    {
        d=pair==Pair::PointFace?PointTriangle(Vec(x[0]),Vec(x[1]),Vec(x[2]),Vec(x[3])):
            Segments(Vec(x[0]),Vec(x[1]),Vec(x[2]),Vec(x[3]));
        d.gap=glm::length(d.delta);
    }
    else d=Capsule(x,pair==Pair::PointCapsule?1:pair==Pair::EdgeCapsule?2:3);
    d.gap-=target;
    return d;
}

template<Pair type>
SweepResult Advance(Pair requested,const Features& start,const Features& end,double target,Impact& out)
{
    constexpr bool hull=type!=Pair::PointFace && type!=Pair::EdgeEdge;
    const auto pair=hull?requested:type;
    const auto closest=[&](const Features& p,double offset){
        if constexpr(type==Pair::PointCapsule)return Closest(pair,p,offset);
        Distance q;
        if constexpr(type==Pair::PointFace)q=PointTriangle(Vec(p[0]),Vec(p[1]),Vec(p[2]),Vec(p[3]));
        else q=Segments(Vec(p[0]),Vec(p[1]),Vec(p[2]),Vec(p[3]));
        q.gap=glm::length(q.delta)-offset;
        return q;
    };
    const int split=pair==Pair::FaceCapsule?3:(pair==Pair::EdgeEdge || pair==Pair::EdgeCapsule)?2:1;
    const int count=hull?split+2:4;
    Features x{},velocity{};
    for(int i=0;i<count;++i)velocity[i]=end[i]-start[i];
    double time=0;
    Vec axis(0);
    bool haveDirection=false;
    for(int step=0;step<64;++step)
    {
        if(step==0)x=start;
        else for(int i=0;i<count;++i)x[i]=start[i]+time*velocity[i];
        const auto q=closest(x,target);
        const double length=glm::length(q.delta);
        if(!std::isfinite(q.gap) || !(length>0))return SweepResult::Indeterminate;
        const Vec n=q.delta/length;
        if(q.gap<=1.e-10)
        {
            out={q,n,time};return SweepResult::Hit;
        }
        // 支撑平面分离下界，包含两侧变形与端球半径变化，不依赖端点的间隙同号。
        double advance=2;
        for(int i=0;i<split;++i)for(int j=split;j<count;++j)
        {
            const double closing=glm::dot(n,Vec(velocity[j]-velocity[i]))+(hull?velocity[j].w:0.);
            if(closing<=0)continue;
            // 每个支撑点对都有各自的投影余量，不能将最小间隙与完全不同的最快端点拼接。
            const auto slack=glm::dot(n,Vec(x[i]-x[j]))-(hull?x[j].w:0.)-target;
            advance=std::min(advance,std::max(q.gap,slack)/closing);
        }
        // 对剩余时间线性插值两端的分离轴。凸组合长度不超过 1，因此投影大于
        // 厚度是安全的排除条件。对每个支撑点对解二次间隙第一次触零的时间下界。
        if(step>=1 && advance<=1-time)
        {
            if(step==1)
            {
                const auto right=closest(end,target);
                haveDirection=Dot(right.delta)>0;
                if(haveDirection)axis=glm::normalize(right.delta);
            }
            if(haveDirection)
            {
                double fraction=2;
                const double limit=target+1.e-11;
                for(int i=0;i<split;++i)for(int j=split;j<count;++j)
                {
                    const auto u=Vec(x[i]-x[j]),v=Vec(end[i]-end[j]);
                    const double a=glm::dot(n,u)-limit-(hull?x[j].w:0.);
                    const double b=glm::dot(axis,v)-limit-(hull?end[j].w:0.);
                    const double m=glm::dot(n,v)+glm::dot(axis,u)-2*limit-(hull?x[j].w+end[j].w:0.);
                    if(a<=0){fraction=0;break;}
                    if(b>0 && m>=0)continue;
                    const double det=m*m-4*a*b;
                    if(det<0)continue;
                    const double root=std::sqrt(det);
                    const double f=m>0? (m+root)/(m+root-2*b):2*a/(2*a+root-m);
                    fraction=std::min(fraction,f);
                }
                if(fraction>1)return SweepResult::Clear;
                advance=std::max(advance,(1-time)*fraction);
            }
        }
        if(advance>1-time)return SweepResult::Clear;
        const double next=std::min(1.,time+advance);
        if(!(next>time))return SweepResult::Indeterminate;
        time=next;
    }
    // 近乎平行的擦碰可能使固定法线的推进步长趋于零。对剩余区间插值两端
    // 的分离轴，用二次 Bernstein 系数证明全段分离，否则按时间顺序二分。
    auto refine=[&](auto&& visit,double a,double b,int depth)->SweepResult{
        Features lo{},hi{};
        for(int i=0;i<count;++i){lo[i]=start[i]+a*velocity[i];hi[i]=start[i]+b*velocity[i];}
        const auto left=closest(lo,target),right=closest(hi,target);
        if(!(Dot(left.delta)>0))return SweepResult::Indeterminate;
        const Vec n0=glm::normalize(left.delta);
        if(left.gap<=1.e-10){out={left,n0,a};return SweepResult::Hit;}
        if(right.gap>0)
        {
            const Vec n1=glm::normalize(right.delta);
            bool separated=true;
            for(int i=0;i<split;++i)for(int j=split;j<count;++j)
            {
                const double cross=glm::dot(n0,Vec(hi[i]-hi[j]))+glm::dot(n1,Vec(lo[i]-lo[j]));
                separated=separated && cross>2*target+(hull?lo[j].w+hi[j].w:0.);
            }
            if(separated)return SweepResult::Clear;
        }
        if(depth==0)
        {
            if(right.gap<=1.e-10){out={left,n0,a};return SweepResult::Hit;}
            return SweepResult::Indeterminate;
        }
        const double mid=.5*(a+b);
        const auto first=visit(visit,a,mid,depth-1);
        return first==SweepResult::Clear?visit(visit,mid,b,depth-1):first;
    };
    return refine(refine,time,1.,26);
}

SweepResult Sweep(Pair pair,const Features& start,const Features& end,double target,Impact& out)
{
    if(pair==Pair::PointFace)return Advance<Pair::PointFace>(pair,start,end,target,out);
    if(pair==Pair::EdgeEdge)return Advance<Pair::EdgeEdge>(pair,start,end,target,out);
    return Advance<Pair::PointCapsule>(pair,start,end,target,out);
}
}
