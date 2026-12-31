#include "VansClothTopology.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <tuple>

namespace VansEngine
{
namespace
{
using Topology=VansClothTopology;
using Index=Topology::Index;
using Key=std::pair<Index,Index>;
struct Side { Index a,b,c,face; };

template<class Constraint>
void Color(const VansClothPreparedMesh& mesh,std::vector<Constraint>& items,std::vector<Index>& batches)
{
    // A kinematic point can be read concurrently. Color only the actual writes.
    std::vector<std::vector<Index>> used(mesh.cookParticles.size());
    std::vector<Index> colors(items.size()),stamp,counts;
    for(Index i=0;i<items.size();++i)
    {
        for(auto p:items[i].points)for(auto c:used[p])stamp[c]=i;
        Index c=0;
        while(c<stamp.size() && stamp[c]==i)++c;
        if(c==stamp.size()){stamp.push_back(i);counts.push_back(0);}
        colors[i]=c;++counts[c];
        for(auto p:items[i].points)if(mesh.cookParticles[p].w>0)used[p].push_back(c);
    }
    batches.resize(counts.size()+1);
    std::partial_sum(counts.begin(),counts.end(),batches.begin()+1);
    auto offset=batches;
    std::vector<Constraint> sorted(items.size());
    for(Index i=0;i<items.size();++i)sorted[offset[colors[i]]++]=items[i];
    items.swap(sorted);
}

// 代理包络无法区分共用支撑的两片表面。对静止时已经接近共面的源特征，
// 保存内部最近的源特征，运行时连续复核。完整代理碰撞仍照常执行。
void Tethers(const VansClothPreparedMesh& mesh,Topology& t)
{
    // Multi-source Dijkstra on welded edges. Disconnected unpinned parts remain free.
    using Neighbor=std::pair<Index,float>;
    std::vector<std::vector<Neighbor>> neighbors(mesh.cookParticles.size());
    for(const auto& e:t.edges)
    {
        neighbors[e.a].emplace_back(e.b,e.length);
        neighbors[e.b].emplace_back(e.a,e.length);
    }
    using Entry=std::tuple<double,Index,Index>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> queue;
    std::vector<double> distance(neighbors.size(),(std::numeric_limits<double>::max)());
    std::vector<Index> origin(neighbors.size(),UINT32_MAX);
    for(auto p:mesh.pinnedParticles)
    {
        queue.emplace(0,p,p);distance[p]=0;origin[p]=p;
    }
    while(!queue.empty())
    {
        const auto [length,pin,p]=queue.top();queue.pop();
        if(length!=distance[p] || pin!=origin[p])continue;
        for(const auto& [q,cost]:neighbors[p])
        {
            const double d=length+cost;
            if(d<distance[q] || (d==distance[q] && pin<origin[q]))
            {
                distance[q]=d;origin[q]=pin;queue.emplace(d,pin,q);
            }
        }
    }
    for(auto p:t.freePoints)if(origin[p]!=UINT32_MAX)t.tethers.push_back({p,origin[p],float(distance[p])});
}
}

void VansBuildClothComponents(const VansClothPreparedMesh& mesh,VansClothTopology& t)
{
    // 分离的网格岛之间没有共享的材料约束。只在这种情况下保留跨岛的几何扫掠。
    t.component.resize(mesh.cookParticles.size());
    std::iota(t.component.begin(),t.component.end(),0u);
    auto root=[&](Index p){
        while(t.component[p]!=p)
        {
            t.component[p]=t.component[t.component[p]];
            p=t.component[p];
        }
        return p;
    };
    for(const auto& e:t.edges)t.component[root(e.a)]=root(e.b);
    bool separate=false;
    for(Index i=0;i<t.component.size();++i)
    {
        t.component[i]=root(i);
        if(t.component[i]!=t.component[0])separate=true;
    }
    if(!separate)t.component.clear();
}

bool VansBuildClothTopology(const VansClothPreparedMesh& mesh,VansClothTopology& result,std::string& error)
{
    error.clear();
    const auto& rest=mesh.cookParticles;
    const auto& indices=mesh.particleTriangles;
    if(rest.empty() || indices.empty() || indices.size()%3 || indices.size()>UINT32_MAX ||
        std::any_of(indices.begin(),indices.end(),[&](Index p){return p>=rest.size();}))
    {error="Cloth topology requires a complete indexed triangle mesh";return false;}
    for(auto p:mesh.pinnedParticles)if(p>=rest.size() || rest[p].w!=0)
    {error="Cloth topology has an invalid pin";return false;}
    for(auto v:mesh.originalTriangles)if(v>=mesh.originalToParticle.size())
    {error="Cloth topology has an invalid source face";return false;}
    Topology t;
    for(Index p=0;p<rest.size();++p)if(rest[p].w>0)t.freePoints.push_back(p);
    auto position=[&](Index p){return glm::dvec3(rest[p]);};
    std::map<Key,std::vector<Side>> fans;
    t.facePatch.resize(indices.size()/3);
    std::iota(t.facePatch.begin(),t.facePatch.end(),0u);
    auto patch=[&](Index id){
        while(t.facePatch[id]!=id)
        {
            t.facePatch[id]=t.facePatch[t.facePatch[id]];id=t.facePatch[id];
        }
        return id;
    };
    for(Index i=0;i<indices.size();i+=3)
    {
        std::array<Index,3> v{{indices[i],indices[i+1],indices[i+2]}};
        for(Index k=0;k<3;++k)
        {
            auto a=v[k],b=v[(k+1)%3],c=v[(k+2)%3];
            fans[std::minmax(a,b)].push_back({a,b,c,i/3});
        }
        auto u=position(v[1])-position(v[0]),w=position(v[2])-position(v[0]);
        const double base=glm::length(u),area2=glm::length(glm::cross(u,w));
        if(!std::isfinite(area2) || area2<=2.e-12 || !(base>0))
        {error="Cloth degenerate material triangle "+std::to_string(i/3);return false;}
        if(rest[v[0]].w>0 || rest[v[1]].w>0 || rest[v[2]].w>0)
        {
            t.strains.push_back({v,i/3,float(1/base),float(-glm::dot(u,w)/(base*area2)),
                float(base/area2),float(.5*area2)});
        }
    }
    // Recover unambiguous opposite sides from the pre-reduction source. A collapsed
    // seam still shares endpoints, but carries no invented cross-layer bending moment.
    std::map<Key,std::vector<Index>> source;
    for(Index i=0;i+2<mesh.originalTriangles.size();i+=3)
    {
        const auto* v=mesh.originalTriangles.data()+i;
        for(Index k=0;k<3;++k)
        {
            auto a=mesh.originalToParticle[v[k]],b=mesh.originalToParticle[v[(k+1)%3]];
            if(a==UINT32_MAX || b==UINT32_MAX || a==b)continue;
            auto it=fans.find(std::minmax(a,b));
            if(it!=fans.end() && it->second.size()>2)
                source[{a,b}].push_back(mesh.originalToParticle[v[(k+2)%3]]);
        }
    }
    for(const auto& entry:fans)
    {
        const auto& fan=entry.second;
        const auto a=entry.first.first,b=entry.first.second;
        const auto delta=position(b)-position(a);
        const auto length=glm::length(delta);
        const auto edge=Index(t.edges.size());
        t.edges.push_back({a,b,float(length)});
        if(fan.size()==1)continue;
        const Side* left=nullptr;
        const Side* right=nullptr;
        if(fan.size()==2 && fan[0].a!=fan[1].a && fan[0].c!=fan[1].c)
        {
            left=&fan[0];right=&fan[1];
        }
        else if(fan.size()>2)
        {
            const auto uniqueSide=[&](Index u,Index v)->const Side*{
                auto it=source.find({u,v});
                if(it==source.end() || it->second.size()!=1)return nullptr;
                const Side* side=nullptr;
                for(const auto& s:fan)if(s.a==u && s.c==it->second[0])
                {
                    if(side)return nullptr;
                    side=&s;
                }
                return side;
            };
            left=uniqueSide(a,b);right=uniqueSide(b,a);
            if(!left || !right || left->c==right->c)left=right=nullptr;
        }
        for(const auto& side:fan)if(&side!=left && &side!=right)t.seams.push_back({edge,side.face});
        if(!left)continue;
        auto x=patch(left->face),y=patch(right->face);
        t.facePatch[std::max(x,y)]=std::min(x,y);
        const auto c=left->c,d=right->c;
        if(rest[a].w==0 && rest[b].w==0 && rest[c].w==0 && rest[d].w==0)continue;
        auto axis=position(left->b)-position(left->a);
        auto n=glm::cross(axis,position(c)-position(left->a));
        auto m=glm::cross(position(d)-position(left->a),axis);
        const auto angle=std::atan2(glm::dot(axis/length,glm::cross(n,m)),glm::dot(n,m));
        const auto scale=length*length/(glm::length(n)+glm::length(m));
        t.bends.push_back({{left->a,left->b,c,d},float(angle),float(scale)});
    }
    for(Index i=0;i<t.facePatch.size();++i)t.facePatch[i]=patch(i);
    // 同一原始面上两个端点的支撑权重乘积衡量材料传递量。
    // 仅恢复跨越代理面边界的主要支撑，不重复已有的代理边。
    if(mesh.hasSurfaceSkinning)
    {
        std::set<Key> links;
        for(std::size_t i=0;i<mesh.originalTriangles.size();i+=3)
        {
            const auto* v=mesh.originalTriangles.data()+i;
            for(int j=0;j<3;++j)
            {
                const auto& x=mesh.surfaceEmbeddings[v[j]];
                const auto& y=mesh.surfaceEmbeddings[v[(j+1)%3]];
                for(int s=0;s<3;++s)for(int k=0;k<3;++k)
                {
                    if(x.weights[s]*y.weights[k]<.1f)continue;
                    const auto a=x.particles[s],b=y.particles[k];
                    if(a==b || (rest[a].w==0 && rest[b].w==0))continue;
                    const Key key=std::minmax(a,b);
                    if(fans.find(key)==fans.end())links.insert(key);
                }
            }
        }
        for(const auto [a,b]:links)t.sourceLinks.push_back({a,b,float(glm::length(position(a)-position(b)))});
        // 重心锚点的间距比源边长超过两成时，较小的代理应变就能放大为可见裂缝。
        // 将这些源材料方向的应变拉回到粒子空间，渲染顶点与最终边长始终只读。
        std::set<Key> processed;
        for(std::size_t i=0;i<mesh.originalTriangles.size();i+=3)
        {
            const auto* face=mesh.originalTriangles.data()+i;
            for(unsigned j=0;j<3;++j)
            {
                const auto a=face[j],b=face[(j+1)%3];
                if(!processed.insert(std::minmax(a,b)).second)continue;
                Topology::Transfer link;
                const auto append=[&](Index v,float sign){
                    const auto& e=mesh.surfaceEmbeddings[v];
                    for(int k=0;k<3;++k)if(e.weights[k]>0)
                    {
                        Index p=0;
                        while(p<link.count && link.points[p]!=e.particles[k])++p;
                        if(p==link.count)link.points[link.count++]=e.particles[k];
                        link.weights[p]+=sign*e.weights[k];
                    }
                };
                append(a,1);append(b,-1);
                glm::dvec3 axis(0);bool dynamic=false;
                for(Index k=0;k<link.count;++k)
                {
                    axis+=position(link.points[k])*double(link.weights[k]);
                    dynamic|=rest[link.points[k]].w>0 && std::abs(link.weights[k])>1.e-5f;
                }
                const auto length=glm::length((mesh.restLocalVertices[a]-mesh.restLocalVertices[b])*mesh.initialScale);
                link.length=float(glm::length(axis));
                if(dynamic && length>1.e-7f && link.length>1.2f*length)
                {
                    // 支撑约束只在折层拉开时工作。用源边的材料应变留出正常折叠余量，
                    // 避免高分辨率面上成百条相似约束将同一小组自由点锁死。
                    link.length+=.10f*length;
                    t.transfers.push_back(link);
                }
            }
        }
    }
    Tethers(mesh,t);
    VansBuildClothComponents(mesh,t);
    // 烘焙代理的空间分辨率及支撑密度只影响内核系数，不改变粒子、质量和物理厚度。
    if(mesh.hasSurfaceSkinning && !t.strains.empty())
    {
        // 沿源网格面积积分残差二阶矩。极端残差只用于碰撞包络，不支配整块布的弯曲。
        double moment=0,weight=0;
        for(std::size_t f=0;f<mesh.originalTriangles.size();f+=3)
        {
            const auto* v=mesh.originalTriangles.data()+f;
            const auto base=mesh.restLocalVertices[v[0]];
            const auto ab=(mesh.restLocalVertices[v[1]]-base)*mesh.initialScale;
            const auto ac=(mesh.restLocalVertices[v[2]]-base)*mesh.initialScale;
            const double area2=glm::length(glm::cross(ab,ac));
            for(int j=0;j<3;++j)
            {
                const auto r=mesh.surfaceEmbeddings[v[j]].restOffset;
                moment+=area2*glm::dot(r,r);weight+=area2;
            }
        }
        double sumArea=0;
        // 对自由区域积分无向法线的二阶矩，正反绕序和整体转动都不影响折痕统计。
        glm::dmat3 normals(0.);
        for(const auto& s:t.strains)
        {
            const auto [i,j,k]=s.points;
            auto n=glm::normalize(glm::cross(position(j)-position(i),position(k)-position(i)));
            normals+=glm::outerProduct(n,n)*double(s.area);
            sumArea+=s.area;
        }
        normals/=sumArea;
        const double spread=.5*std::max(0.,1.-glm::dot(normals[0],normals[0])-
            glm::dot(normals[1],normals[1])-glm::dot(normals[2],normals[2]));
        double length=0;
        for(const auto& link:t.tethers)length+=link.length;
        if(!t.tethers.empty())length/=t.tethers.size();
        const float area=float(sumArea/t.strains.size());
        // 按无向面法线的离散度及绑定残差估计重叠区域的挡风。
        // 上限按双层截面分摊迎风面积。平片保持原值，阻尼只取作者设置。
        const float unresolved=weight>0?float(moment/weight)/area:0.f;
        const float foldsPerMeter=float(spread)*(1.f+8.f*unresolved)/std::sqrt(area);
        t.windExposure=1.f/(1.f+glm::clamp(.46f*(foldsPerMeter-3.f),0.f,1.f));
        // 当一个代理面跨过大量源三角形，局部铰链不足以传递固定边的转动。
        // 只对近似直线的固定边引入长程项，宽面钉扎和非连续固定区域不使用。
        constexpr float coarseArea=.01f;
        // 单一悬挂轴不能跨岛传递力矩，断片保留自身的局部弯曲约束。
        if(t.component.empty() && area>coarseArea && mesh.pinnedParticles.size()>1)
        {
            auto far=[&](Index from){
                auto length2=[&](Index p){auto v=position(p)-position(from);return glm::dot(v,v);};
                return *std::max_element(mesh.pinnedParticles.begin(),mesh.pinnedParticles.end(),
                    [&](Index a,Index b){return length2(a)<length2(b);});
            };
            const auto anchor=far(mesh.pinnedParticles.front());
            const auto line=position(far(anchor))-position(anchor);
            const double span=glm::length(line);
            if(span>1.e-6)
            {
                const auto axis=line/span;
                double width=0;
                for(auto p:mesh.pinnedParticles)
                    width=std::max(width,glm::length(glm::cross(position(p)-position(anchor),axis)));
                t.suspensionAxis=glm::vec3(axis);
                const float resolution=glm::clamp((area-coarseArea)/(.0625f-coarseArea),0.f,1.f);
                t.suspensionWeight=resolution*resolution*std::max(0.f,1.f-float(20*width/span));
                if(t.suspensionWeight>0)
                {
                    std::vector<bool> attached(rest.size(),false);
                    for(auto edge:t.edges)
                    {
                        if(rest[edge.a].w==0)attached[edge.b]=true;
                        if(rest[edge.b].w==0)attached[edge.a]=true;
                    }
                    for(auto p:t.freePoints)if(!attached[p])t.suspended.push_back(p);
                }
            }
        }
        const float density=float(t.transfers.size())/float(t.strains.size());
        const float overlap=std::max(1.f,.625f*density);
        t.membraneComplianceScale=1.f+.5f*density*density+6000.f*area*area;
        const float variance=weight>0?float(moment/weight):0.f;
        // 薄壳等效二阶矩。只为有显著绑定残差的折层增加抗弯，限制残差放大和密集支撑的叠加。
        constexpr float resolution=.005f;
        const auto fold=float(spread*length);
        const auto momentScale=std::min(1.f,variance/(resolution*resolution));
        const auto inertia=momentScale*std::min(.00025f,variance+momentScale*fold*fold/24.f);
        t.bendingComplianceScale=1.f/(1.f+12000000.f*inertia/(overlap*overlap*overlap));
    }
    Color(mesh,t.strains,t.strainBatches);
    Color(mesh,t.bends,t.bendBatches);
    result=std::move(t);
    return true;
}
}
