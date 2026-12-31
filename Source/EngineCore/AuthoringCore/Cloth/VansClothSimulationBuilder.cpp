#include "VansClothSimulationBuilder.h"
#include "../../RenderCore/GeometryCore/VansTriangleGeometryQuery.h"
#include <meshoptimizer.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <queue>
#include <set>
#include <unordered_map>

namespace Vans
{
namespace
{
enum class BakeAttempt { Complete, InvalidInput, NeedsMoreDetail, RetryProtected };

bool BuildMembraneSurface(const VansEngine::VansClothPreparedMesh& full,float maximumThickness,
    const std::vector<unsigned char>& locks,std::vector<std::vector<std::uint32_t>>& adjacent,
    std::vector<std::uint32_t>& indices,std::uint32_t& mergedPairs,std::string& error)
{
    using namespace VansGraphics;
    const auto count=std::uint32_t(full.cookParticles.size());
    const auto point=[&](std::uint32_t p){return glm::vec3(full.cookParticles[p]);};
    const auto edgeKey=[](std::uint32_t a,std::uint32_t b){return (std::uint64_t(std::min(a,b))<<32)|std::max(a,b);};
    struct VansShellComponent {bool closed=true;double volume=0;};
    struct VansShellEdge {unsigned count=0;int orientation=0;};
    std::vector<std::uint32_t> component(count,UINT32_MAX);std::vector<VansShellComponent> components;
    for(std::uint32_t p=0;p<count;++p)if(component[p]==UINT32_MAX)
    {
        const auto id=std::uint32_t(components.size());components.push_back({});
        std::vector<std::uint32_t> queue{p};component[p]=id;
        for(std::size_t i=0;i<queue.size();++i)for(const auto q:adjacent[queue[i]])
            if(component[q]==UINT32_MAX){component[q]=id;queue.push_back(q);}
    }
    std::unordered_map<std::uint64_t,VansShellEdge> edges;
    std::vector<glm::vec3> normals(count,glm::vec3(0));std::vector<VansGeometryTriangle> triangles;
    for(std::uint32_t t=0;t<full.particleTriangles.size();t+=3)
    {
        const auto a=full.particleTriangles[t],b=full.particleTriangles[t+1],c=full.particleTriangles[t+2];
        const auto pa=point(a),pb=point(b),pc=point(c),normal=glm::cross(pb-pa,pc-pa);
        components[component[a]].volume+=glm::dot(glm::dvec3(pa),glm::cross(glm::dvec3(pb),glm::dvec3(pc)))/6.0;
        triangles.push_back({pa,pb,pc,glm::vec3(0),t/3,true});
        for(unsigned k=0;k<3;++k)
        {
            const auto p=full.particleTriangles[t+k],q=full.particleTriangles[t+(k+1)%3];normals[p]+=normal;
            auto& edge=edges[edgeKey(p,q)];++edge.count;edge.orientation+=p<q?1:-1;
        }
    }
    for(const auto& [key,edge]:edges)if(edge.count!=2 || edge.orientation!=0)
        components[component[std::uint32_t(key>>32)]].closed=false;
    VansTriangleGeometryQuery query;if(!query.Build(std::move(triangles),error))return false;
    std::vector<std::uint32_t> opposite(count,UINT32_MAX);
    const float epsilon=std::max(1.e-7f,maximumThickness*1.e-4f);
    for(std::uint32_t p=0;p<count;++p)
    {
        const auto& body=components[component[p]];
        if(!body.closed || std::abs(body.volume)<=1.e-12 || glm::dot(normals[p],normals[p])<1.e-14f)continue;
        const float orientation=body.volume>0?1.f:-1.f;
        const auto direction=-orientation*glm::normalize(normals[p]);VansGeometryHit hit;
        if(!query.Raycast(point(p)+direction*epsilon,direction,maximumThickness,hit,epsilon) ||
            orientation*glm::dot(hit.normal,direction)<=0)continue;
        float nearest=maximumThickness*maximumThickness;
        for(unsigned k=0;k<3;++k)
        {
            const auto q=full.particleTriangles[hit.owner*3+k];
            if(q==p || component[q]!=component[p] || glm::dot(normals[p],normals[q])>=0)continue;
            const float distance=glm::dot(point(q)-hit.position,point(q)-hit.position);
            if(glm::distance(point(q),point(p))>maximumThickness)continue;
            if(distance<nearest){nearest=distance;opposite[p]=q;}
        }
    }
    std::vector<std::uint32_t> side(count),canonical(count),sizes(count,0);std::iota(side.begin(),side.end(),0);std::iota(canonical.begin(),canonical.end(),0);
    const auto root=[&](std::uint32_t p){while(side[p]!=p){side[p]=side[side[p]];p=side[p];}return p;};
    // 只沿正反面共有的对应边传播面归属；厚度侧面的单条对角线不能连接两张布面。
    for(const auto& [key,edge]:edges)
    {
        const auto p=std::uint32_t(key>>32),q=std::uint32_t(key),a=opposite[p],b=opposite[q];
        if(a==UINT32_MAX || b==UINT32_MAX || opposite[a]!=p || opposite[b]!=q || a==q || !edges.count(edgeKey(a,b)))continue;
        const auto x=root(p),y=root(q);side[std::max(x,y)]=std::min(x,y);
    }
    for(std::uint32_t p=0;p<count;++p)++sizes[root(p)];
    mergedPairs=0;
    for(std::uint32_t p=0;p<count;++p)
    {
        const auto q=opposite[p];if(q==UINT32_MAX || q<=p || opposite[q]!=p)continue;
        adjacent[p].push_back(q);adjacent[q].push_back(p);
        const auto a=root(p),b=root(q);
        if(a==b || sizes[a]<3 || sizes[b]<3 || locks[p] || locks[q])continue;
        canonical[a<b?q:p]=a<b?p:q;++mergedPairs;
    }
    std::set<std::array<std::uint32_t,3>> seen;indices.clear();indices.reserve(full.particleTriangles.size());
    for(std::size_t t=0;t<full.particleTriangles.size();t+=3)
    {
        std::array<std::uint32_t,3> triangle;unsigned removedSide=0;
        for(unsigned k=0;k<3;++k){const auto p=full.particleTriangles[t+k];triangle[k]=canonical[p];removedSide+=canonical[p]!=p;}
        if(removedSide==3 || triangle[0]==triangle[1] || triangle[0]==triangle[2] || triangle[1]==triangle[2])continue;
        auto key=triangle;std::sort(key.begin(),key.end());if(!seen.insert(key).second)continue;
        indices.insert(indices.end(),triangle.begin(),triangle.end());
    }
    return true;
}

// The rotation of a surface residual amplifies roundoff when oriented areas
// cancel, or when the projected tangent is very short. Estimate the first-order
// error for a micron of positional uncertainty and retain only affected vertices.
bool ProtectUnstableBindings(const VansEngine::VansClothPreparedMesh& m,
    const VansEngine::VansClothPreparedMesh& source,std::vector<unsigned char>& locked)
{
    if(!m.hasSurfaceSkinning)return false;
    const auto count=m.cookParticles.size();
    std::vector<glm::dvec3> normal(count,glm::dvec3(0));
    std::vector<double> condition(count,0);
    const auto point=[&](auto p){return glm::dvec3(m.cookParticles[p]);};
    for(std::size_t t=0;t<m.particleTriangles.size();t+=3)
    {
        const auto* face=m.particleTriangles.data()+t;
        auto a=point(face[0]),b=point(face[1]),c=point(face[2]);
        auto n=glm::cross(b-a,c-a);
        const auto perimeter=glm::length(b-a)+glm::length(c-b)+glm::length(a-c);
        for(int i=0;i<3;++i)
        {
            normal[face[i]]+=n;
            condition[face[i]]+=perimeter;
        }
    }
    for(std::size_t p=0;p<count;++p)
    {
        const auto edge=point(m.surfaceFrameNeighbors[p])-point(p);
        const double area=glm::length(normal[p]);
        const double projected=area>0?glm::length(glm::cross(normal[p],edge))/area:0;
        condition[p]=(condition[p]/std::max(area,1.e-12)*glm::length(edge)+2)/std::max(projected,1.e-12);
    }
    bool changed=false;
    for(std::size_t i=0;i<m.surfaceEmbeddings.size();++i)
    {
        if(m.originalToParticle[i]!=UINT32_MAX)continue;
        const auto& e=m.surfaceEmbeddings[i];
        double gain=0;
        for(int k=0;k<3;++k)gain+=condition[e.particles[k]]*e.weights[k];
        const auto id=source.originalToParticle[i];
        if(gain*glm::length(e.restOffset)>16 && !locked[id])
        {locked[id]=1;changed=true;}
    }
    return changed;
}

BakeAttempt BuildAtDetail(const VansEngine::VansClothMeshInput& source,const std::string& fingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,const std::vector<std::uint32_t>& pins,
    const VansEngine::VansClothSettings& material,const VansEngine::VansClothSimulationBakeSettings& settings,
    std::vector<unsigned char>& locked,VansEngine::VansClothSimulationMesh& output,VansClothSimulationBakeReport& report,std::string& error)
{
    using namespace VansEngine;
    error.clear();report={};
    if(!std::isfinite(settings.triangleRatio)||settings.triangleRatio<=0||settings.triangleRatio>1||
        !std::isfinite(settings.maximumErrorMeters)||settings.maximumErrorMeters<=0)
    {error="Cloth bake requires triangleRatio (0,1] and a positive finite metre error";return BakeAttempt::InvalidInput;}
    VansClothPreparedMesh full;
    if(!VansPrepareClothMesh(source,fingerprint,weldGroups,pins,material,std::nullopt,full,error))return BakeAttempt::InvalidInput;
    const auto count=full.cookParticles.size();
    locked.resize(count,0);
    auto locks=locked;
    for(const auto p:full.pinnedParticles)locks[p]=1;
    std::vector<std::vector<std::uint32_t>> adjacent(count),incident(count);
    for(std::size_t t=0;t<full.particleTriangles.size();t+=3)for(unsigned k=0;k<3;++k)
    {
        const auto a=full.particleTriangles[t+k],b=full.particleTriangles[t+(k+1)%3];
        adjacent[a].push_back(b);adjacent[b].push_back(a);
    }
    std::vector<std::uint32_t> membrane;
    if(!BuildMembraneSurface(full,settings.maximumErrorMeters,locks,adjacent,membrane,report.mergedThicknessPairs,error))return BakeAttempt::InvalidInput;
    report.simulationSourceTriangles=std::uint32_t(membrane.size()/3);
    std::vector<std::uint32_t> indices(membrane.size());
    // 规则化指标还包含三角形形状代价，不能误当成米制表面误差。
    // 先按目标密度优化，再由下方逐点映射检查严格限制真实几何误差。
    const auto size=settings.triangleRatio>=1?membrane.size():meshopt_simplifyWithAttributes(indices.data(),membrane.data(),membrane.size(),
        &full.cookParticles[0].x,count,sizeof(glm::vec4),nullptr,0,nullptr,0,locks.data(),
        std::max(std::size_t(3),std::size_t(membrane.size()*settings.triangleRatio)/3*3),
        1.f,meshopt_SimplifyRegularize);
    if(settings.triangleRatio>=1)indices=membrane;
    if(size<3){error="Cloth simplification removed its simulation surface";return BakeAttempt::NeedsMoreDetail;}
    indices.resize(size);
    std::vector<std::uint32_t> sourceVertex(count,UINT32_MAX);
    for(std::uint32_t v=0;v<source.vertexCount;++v)
        if(sourceVertex[full.originalToParticle[v]]==UINT32_MAX)sourceVertex[full.originalToParticle[v]]=v;
    for(auto& neighbors:adjacent)
    {std::sort(neighbors.begin(),neighbors.end());neighbors.erase(std::unique(neighbors.begin(),neighbors.end()),neighbors.end());}
    std::vector<VansGraphics::VansGeometryTriangle> triangles;
    for(std::size_t t=0;t<indices.size();t+=3)
    {
        triangles.push_back({glm::vec3(full.cookParticles[indices[t]]),glm::vec3(full.cookParticles[indices[t+1]]),
            glm::vec3(full.cookParticles[indices[t+2]])});
        for(unsigned k=0;k<3;++k)incident[indices[t+k]].push_back(std::uint32_t(t/3));
    }
    for(const auto pin:full.pinnedParticles)if(incident[pin].empty())
    {error="Cloth simplification did not retain an explicit suspension particle";return BakeAttempt::NeedsMoreDetail;}
    VansClothSimulationMesh next;
    next.sourceBindingFingerprint=VansClothSimulationBindingFingerprint(fingerprint,weldGroups,pins);
    for(const auto index:indices)next.triangles.push_back(sourceVertex[index]);
    std::vector<VansClothSimulationMesh::SurfaceBinding> bindings(count);
    std::vector<std::uint32_t> seenTriangle(triangles.size(),0);
    std::vector<double> distances(count);
    std::uint32_t generation=0;
    report.sourceParticles=std::uint32_t(count);report.sourceTriangles=std::uint32_t(full.particleTriangles.size()/3);
    report.simulationTriangles=std::uint32_t(triangles.size());
    for(const auto& faces:incident)if(!faces.empty())++report.simulationParticles;
    for(std::uint32_t p=0;p<count;++p)
    {
        if(!incident[p].empty())
        {
            auto& binding=bindings[p];binding.triangle=incident[p].front();binding.weights=glm::vec3(0);
            for(unsigned k=0;k<3;++k)if(indices[binding.triangle*3+k]==p)binding.weights[k]=1;
            continue;
        }
        ++generation;std::fill(distances.begin(),distances.end(),(std::numeric_limits<double>::max)());
        using Entry=std::pair<double,std::uint32_t>;
        std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> queue;
        distances[p]=0;queue.emplace(0,p);
        const auto point=glm::dvec3(full.cookParticles[p]);
        double best=(std::numeric_limits<double>::max)(),searchRadius=(std::numeric_limits<double>::max)();
        glm::dvec3 bestPoint{};bool found=false;
        auto& binding=bindings[p];
        // 按真实边长的源表面距离搜索，而不是按固定跳数提前停止。
        // 布面正反不决定绑定归属；局部源拓扑与厚度对应关系约束实际搜索。
        while(!queue.empty())
        {
            const auto [travel,v]=queue.top();queue.pop();
            if(travel!=distances[v])continue;
            if(found && travel>searchRadius+1.e-9)break;
            for(const auto candidate:incident[v])if(seenTriangle[candidate]!=generation)
            {
                seenTriangle[candidate]=generation;
                const auto& triangle=triangles[candidate];
                const auto closest=VansGraphics::VansTriangleGeometryQuery::ClosestPointOnTriangle(triangle,point);
                const double distance=glm::dot(closest-point,closest-point);
                if(distance>double(settings.maximumErrorMeters)*settings.maximumErrorMeters)continue;
                if(!found)
                {
                    // 最近的保留顶点不保证属于最近的物理面；搜索该面一条边长内的源表面邻域。
                    // 固定首个邻域半径，避免沿折叠布面无限扩展而绑定到另一层。
                    searchRadius=travel+std::max({glm::distance(glm::dvec3(triangle.a),glm::dvec3(triangle.b)),
                        glm::distance(glm::dvec3(triangle.b),glm::dvec3(triangle.c)),
                        glm::distance(glm::dvec3(triangle.c),glm::dvec3(triangle.a))});
                }
                if(!found || distance<best || (distance==best && candidate<binding.triangle))
                {found=true;best=distance;bestPoint=closest;binding.triangle=candidate;}
            }
            for(const auto neighbor:adjacent[v])
            {
                const double nextDistance=travel+glm::distance(glm::dvec3(full.cookParticles[v]),glm::dvec3(full.cookParticles[neighbor]));
                if(nextDistance<distances[neighbor]){distances[neighbor]=nextDistance;queue.emplace(nextDistance,neighbor);}
            }
        }
        if(!found){error="Cloth bake has no oriented source-local surface within the mapping error; retain more simulation triangles";return BakeAttempt::NeedsMoreDetail;}
        const auto& triangle=triangles[binding.triangle];
        const auto u=glm::dvec3(triangle.b-triangle.a),v=glm::dvec3(triangle.c-triangle.a),w=bestPoint-glm::dvec3(triangle.a);
        const double aa=glm::dot(u,u),ab=glm::dot(u,v),bb=glm::dot(v,v),wa=glm::dot(w,u),wb=glm::dot(w,v),den=aa*bb-ab*ab;
        if(den<=1.e-24){error="Cloth bake produced a degenerate binding triangle";return BakeAttempt::NeedsMoreDetail;}
        const double y=(bb*wa-ab*wb)/den,z=(aa*wb-ab*wa)/den;
        binding.weights=glm::max(glm::vec3(float(1-y-z),float(y),float(z)),glm::vec3(0));
        binding.weights/=binding.weights.x+binding.weights.y+binding.weights.z;
        report.maximumSurfaceOffsetMeters=std::max(report.maximumSurfaceOffsetMeters,float(std::sqrt(best)));
    }
    for(const auto p:full.originalToParticle)next.surfaceBindings.push_back(bindings[p]);
    // 几何简化的二次误差不是逐点距离承诺；单独验证实际表面映射误差。
    if(report.maximumSurfaceOffsetMeters>settings.maximumErrorMeters)
    {error="Cloth surface mapping exceeds the requested geometric error; retain more simulation triangles";return BakeAttempt::NeedsMoreDetail;}
    VansClothPreparedMesh validated;
    if(!VansPrepareClothMesh(source,fingerprint,weldGroups,pins,material,next,validated,error))return BakeAttempt::InvalidInput;
    if(ProtectUnstableBindings(validated,full,locked))return BakeAttempt::RetryProtected;
    output=std::move(next);return BakeAttempt::Complete;
}
}

bool VansBuildClothSimulationMesh(const VansEngine::VansClothMeshInput& source,const std::string& fingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,const std::vector<std::uint32_t>& pins,
    const VansEngine::VansClothSettings& material,const VansEngine::VansClothSimulationBakeSettings& settings,
    VansEngine::VansClothSimulationMesh& output,VansClothSimulationBakeReport& report,std::string& error)
{
    auto detail=settings;
    std::vector<unsigned char> locked;
    for(unsigned attempt=0;attempt<16;++attempt)
    {
        const auto result=BuildAtDetail(source,fingerprint,weldGroups,pins,material,detail,locked,output,report,error);
        if(result==BakeAttempt::RetryProtected)
        {
            error="Cloth bake could not stabilize the surface frame on collapsed vertices";
            continue;
        }
        if(result==BakeAttempt::Complete)return true;
        if(result==BakeAttempt::InvalidInput || detail.triangleRatio>=1)return false;
        // 比例是优化目标，表面误差和固定点是硬约束；各衣物独立增加必要的模拟细节。
        detail.triangleRatio=std::min(1.f,detail.triangleRatio*1.5f+.05f);
    }
    return false;
}
}
