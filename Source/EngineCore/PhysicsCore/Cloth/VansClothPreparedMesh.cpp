#include "VansClothPreparedMesh.h"
#include "../../Util/VansFileFingerprint.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>

namespace VansEngine
{
namespace
{
glm::mat3 SurfaceFrame(glm::vec3 normal,glm::vec3 tangent,const glm::mat3& fallback)
{
    if(glm::dot(normal,normal)<1.e-14f)normal=fallback[2];
    normal=glm::normalize(normal);tangent-=normal*glm::dot(tangent,normal);
    if(glm::dot(tangent,tangent)<1.e-14f)tangent=fallback[0]-normal*glm::dot(fallback[0],normal);
    if(glm::dot(tangent,tangent)<1.e-14f)tangent=glm::cross(normal,std::abs(normal.y)<.9f?glm::vec3(0,1,0):glm::vec3(1,0,0));
    tangent=glm::normalize(tangent);return {tangent,glm::cross(normal,tangent),normal};
}

bool SourceValid(const VansClothMeshInput& s, std::string& error)
{
    if (!s.vertices || !s.texCoords || !s.indices || s.vertexCount == 0 ||
        s.vertices->size() < std::size_t(s.vertexCount)*8 || s.texCoords->size() < std::size_t(s.vertexCount)*2 ||
        s.indices->empty() || s.indices->size()%3 != 0 ||
        (s.vertexStrideBytes != 16 && s.vertexStrideBytes != 24))
    { error="Cloth mesh requires complete retained CPU vertices, UVs, triangles and a 16/24-byte layout"; return false; }
    for (const auto index : *s.indices)
        if (index < 0 || std::uint32_t(index) >= s.vertexCount)
        { error="Cloth mesh triangle index exceeds its vertex count"; return false; }
    for (std::size_t i=0;i<std::size_t(s.vertexCount)*8;++i)
        if (!std::isfinite((*s.vertices)[i]))
        { error="Cloth rest vertex contains a nonfinite value"; return false; }
    for (std::size_t i=0;i<std::size_t(s.vertexCount)*2;++i)
        if (!std::isfinite((*s.texCoords)[i]) || std::abs((*s.texCoords)[i])>65504.0f)
        { error="Cloth UV exceeds the finite half-float geometry range"; return false; }
    for(std::uint32_t vertex=0;vertex<s.vertexCount;++vertex) for(unsigned axis=0;axis<3;++axis)
        if(std::abs((*s.vertices)[std::size_t(vertex)*8+axis])>65504.0f)
        {error="Cloth rest position exceeds the finite half-float geometry range";return false;}
    return true;
}
}

bool VansClothGeometryFingerprint(const VansClothMeshInput& source, std::string& fingerprint, std::string& error)
{
    error.clear();
    if (!SourceValid(source,error)) return false;
    auto hash=Vans::ContinueUint64LittleEndianFnv1a64(Vans::VANS_FNV1A64_OFFSET_BASIS,source.vertexCount);
    hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,source.vertexStrideBytes);
    hash=Vans::ContinueMemoryFnv1a64(hash,source.vertices->data(),std::size_t(source.vertexCount)*8*sizeof(float));
    hash=Vans::ContinueMemoryFnv1a64(hash,source.texCoords->data(),std::size_t(source.vertexCount)*2*sizeof(float));
    for (const int index:*source.indices) hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,std::uint32_t(index));
    std::ostringstream stream;
    stream<<std::hex<<std::setfill('0')<<std::setw(16)<<hash;
    fingerprint=stream.str();
    return true;
}

std::string VansClothSimulationBindingFingerprint(const std::string& geometryFingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,const std::vector<std::uint32_t>& pinnedVertices)
{
    auto hash=Vans::ContinueMemoryFnv1a64(Vans::VANS_FNV1A64_OFFSET_BASIS,geometryFingerprint.data(),geometryFingerprint.size());
    hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,weldGroups.size());
    for(const auto& group:weldGroups)
    {
        hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,group.size());
        for(const auto vertex:group)hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,vertex);
    }
    hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,pinnedVertices.size());
    for(const auto vertex:pinnedVertices)hash=Vans::ContinueUint64LittleEndianFnv1a64(hash,vertex);
    std::ostringstream stream;stream<<std::hex<<std::setfill('0')<<std::setw(16)<<hash;return stream.str();
}

bool VansPrepareClothMesh(const VansClothMeshInput& source, const std::string& expectedFingerprint,
    const std::vector<std::vector<std::uint32_t>>& weldGroups,
    const std::vector<std::uint32_t>& pinnedVertices, const VansClothSettings& settings,
    const std::optional<VansClothSimulationMesh>& simulationMesh,
    VansClothPreparedMesh& output, std::string& error)
{
    VansClothPreparedMesh next;
    if (!VansValidateClothSettings(settings,error) ||
        !VansClothGeometryFingerprint(source,next.geometryFingerprint,error)) return false;
    if (next.geometryFingerprint != expectedFingerprint)
    { error="Cloth meshBinding/geometryFingerprint no longer matches the selected mesh; repair the binding explicitly"; return false; }
    if(simulationMesh && simulationMesh->sourceBindingFingerprint!=
        VansClothSimulationBindingFingerprint(next.geometryFingerprint,weldGroups,pinnedVertices))
    {error="Cloth simulation binding is stale after a geometry, seam or pin change; bake it again";return false;}
    glm::mat3 axes(source.model);
    for (int axis=0;axis<3;++axis)
    {
        next.initialScale[axis]=glm::length(axes[axis]);
        if (!std::isfinite(next.initialScale[axis]) || next.initialScale[axis] < 1.0e-6f)
        { error="Cloth requires a finite positive scale"; return false; }
        axes[axis]/=next.initialScale[axis];
    }
    if (glm::determinant(axes)<=0 || std::abs(glm::dot(axes[0],axes[1]))>1.0e-4f ||
        std::abs(glm::dot(axes[0],axes[2]))>1.0e-4f || std::abs(glm::dot(axes[1],axes[2]))>1.0e-4f)
    { error="Cloth does not accept a reflected or sheared world transform"; return false; }
    for (int row=0;row<4;++row) for(int column=0;column<4;++column)
        if (!std::isfinite(source.model[column][row]))
        { error="Cloth world transform contains a nonfinite value"; return false; }
    next.packedStride=source.vertexStrideBytes/sizeof(std::uint16_t);
    next.massPerArea=settings.massPerArea;
    next.restLocalVertices.resize(source.vertexCount);
    next.texCoords.assign(source.texCoords->begin(),source.texCoords->begin()+std::size_t(source.vertexCount)*2);
    std::vector<std::uint32_t> representatives(source.vertexCount);
    std::iota(representatives.begin(),representatives.end(),0u);
    for (std::uint32_t i=0;i<source.vertexCount;++i)
        next.restLocalVertices[i]=glm::vec3((*source.vertices)[i*8],(*source.vertices)[i*8+1],(*source.vertices)[i*8+2]);
    std::set<std::uint32_t> groupMembers;
    for (const auto& group:weldGroups)
    {
        if (group.size()<2 || group.front()>=source.vertexCount)
        { error="Cloth weld group has an invalid size or vertex"; return false; }
        for (auto vertex:group)
        {
            if (vertex>=source.vertexCount || !groupMembers.insert(vertex).second ||
                glm::distance(next.restLocalVertices[vertex],next.restLocalVertices[group.front()])>1.0e-6f)
            { error="Cloth weld groups must be disjoint and explicitly join coincident vertices"; return false; }
            representatives[vertex]=group.front();
        }
    }
    std::vector<std::uint32_t> particleOfRepresentative(source.vertexCount,UINT32_MAX);
    std::vector<bool> simulated(source.vertexCount,!simulationMesh);
    if(simulationMesh)
    {
        if(simulationMesh->triangles.empty() || simulationMesh->triangles.size()%3 ||
            simulationMesh->surfaceBindings.size()!=source.vertexCount)
        {error="Cloth simulation mesh requires triangles and one baked binding per render vertex";return false;}
        for(const auto vertex:simulationMesh->triangles)
        {
            if(vertex>=source.vertexCount){error="Cloth simulation triangle exceeds the source vertex count";return false;}
            simulated[representatives[vertex]]=true;
        }
        for(const auto vertex:pinnedVertices)
            if(vertex>=source.vertexCount || !simulated[representatives[vertex]])
            {error="Cloth simulation mesh must retain every authored suspension particle";return false;}
    }
    next.originalToParticle.resize(source.vertexCount);
    for (std::uint32_t vertex=0;vertex<source.vertexCount;++vertex)
    {
        if(!simulated[representatives[vertex]]){next.originalToParticle[vertex]=UINT32_MAX;continue;}
        auto& particle=particleOfRepresentative[representatives[vertex]];
        if (particle==UINT32_MAX)
        {
            particle=std::uint32_t(next.cookParticles.size());
            const auto local=next.restLocalVertices[vertex];
            next.simulationRestLocalPositions.push_back(local);
            next.cookParticles.emplace_back(local*next.initialScale,0.0f);
            next.initialWorldParticles.emplace_back(glm::vec3(source.model*glm::vec4(local,1)),0.0f);
            for(int axis=0;axis<3;++axis)
                if(!std::isfinite(next.cookParticles.back()[axis]) || !std::isfinite(next.initialWorldParticles.back()[axis]))
                {error="Cloth scaled or world rest position is nonfinite";return false;}
        }
        next.originalToParticle[vertex]=particle;
    }
    std::vector<double> mass(next.cookParticles.size(),0.0);
    std::set<std::pair<std::uint32_t,std::uint32_t>> sampledEdges;
    next.originalTriangles.reserve(source.indices->size());
    for (const auto index:*source.indices) next.originalTriangles.push_back(std::uint32_t(index));
    const auto& simulationTriangles=simulationMesh?simulationMesh->triangles:next.originalTriangles;
    for (std::size_t triangle=0;triangle<simulationTriangles.size();triangle+=3)
    {
        const auto a=next.originalToParticle[simulationTriangles[triangle]];
        const auto b=next.originalToParticle[simulationTriangles[triangle+1]];
        const auto c=next.originalToParticle[simulationTriangles[triangle+2]];
        const auto pa=glm::vec3(next.cookParticles[a]),pb=glm::vec3(next.cookParticles[b]),pc=glm::vec3(next.cookParticles[c]);
        const double area=0.5*double(glm::length(glm::cross(pb-pa,pc-pa)));
        if (a==b || b==c || a==c || area<=1.0e-12)
        {
            if(simulationMesh){error="Cloth baked simulation triangle is degenerate";return false;}
            ++next.removedTriangles;continue;
        }
        if (!std::isfinite(area)) { error="Cloth scaled triangle area is not finite"; return false; }
        for(const float edge:{glm::distance(pa,pb),glm::distance(pb,pc),glm::distance(pc,pa)})
        {
            if(!std::isfinite(edge) || edge<=0) {error="Cloth rest edge exceeds the supported simulation range";return false;}
            next.minimumEdgeLength=next.minimumEdgeLength>0?std::min(next.minimumEdgeLength,edge):edge;
        }
        for (auto vertex:{a,b,c}) mass[vertex]+=area*settings.massPerArea/3.0;
        next.particleTriangles.insert(next.particleTriangles.end(),{a,b,c});
        next.virtualParticles.push_back({a,b,c,0});
        const std::array<std::pair<std::uint32_t,std::uint32_t>,3> edges{{{a,b},{b,c},{c,a}}};
        for (std::size_t edge=0;edge<edges.size();++edge)
            if (sampledEdges.emplace(std::min(edges[edge].first,edges[edge].second),std::max(edges[edge].first,edges[edge].second)).second)
                next.virtualParticles.push_back({a,b,c,std::uint32_t(edge+1)});
    }
    if (next.particleTriangles.empty()) { error="Cloth mesh has no valid simulation triangles"; return false; }
    next.surfaceEmbeddings.resize(source.vertexCount);
    for(std::uint32_t vertex=0;vertex<source.vertexCount;++vertex)
    {
        auto& embedding=next.surfaceEmbeddings[vertex];
        const auto direct=next.originalToParticle[vertex];
        if(!simulationMesh)
        {embedding.particles={direct,direct,direct};continue;}
        const auto& binding=simulationMesh->surfaceBindings[vertex];
        const auto w=binding.weights;
        if(binding.triangle>=next.particleTriangles.size()/3 || !std::isfinite(w.x)||!std::isfinite(w.y)||!std::isfinite(w.z)||
            glm::any(glm::lessThan(w,glm::vec3(0))) || std::abs(w.x+w.y+w.z-1.f)>1.e-4f)
        {error="Cloth baked surface binding has an invalid triangle or barycentric weights";return false;}
        for(unsigned corner=0;corner<3;++corner)embedding.particles[corner]=next.particleTriangles[binding.triangle*3+corner];
        embedding.weights=w/(w.x+w.y+w.z);
        if(direct!=UINT32_MAX)
        {
            float directWeight=0;
            for(unsigned corner=0;corner<3;++corner)if(embedding.particles[corner]==direct)directWeight+=embedding.weights[corner];
            if(directWeight<1.f-1.e-5f){error="Cloth retained source vertices must bind directly to their simulation particle";return false;}
            embedding.particles={direct,direct,direct};embedding.weights={1,0,0};continue;
        }
        next.hasSurfaceSkinning=true;
        auto& offset=embedding.restOffset;
        offset=next.restLocalVertices[vertex]*next.initialScale;
        for(unsigned corner=0;corner<3;++corner)
            offset-=glm::vec3(next.cookParticles[embedding.particles[corner]])*embedding.weights[corner];
        next.surfaceEnvelope=std::max(next.surfaceEnvelope,glm::length(offset));
    }
    if(simulationMesh)
    {
        // 质量来自原始衣物表面积，经烘焙权重传到模拟粒子；简化几何不能改变材质面密度。
        const auto proxyMass=mass;
        std::fill(mass.begin(),mass.end(),0.0);
        for(std::size_t triangle=0;triangle<next.originalTriangles.size();triangle+=3)
        {
            const auto va=next.originalTriangles[triangle],vb=next.originalTriangles[triangle+1],vc=next.originalTriangles[triangle+2];
            const auto a=next.restLocalVertices[va]*next.initialScale,b=next.restLocalVertices[vb]*next.initialScale,
                c=next.restLocalVertices[vc]*next.initialScale;
            const double area=.5*double(glm::length(glm::cross(b-a,c-a)));
            if(area<=1.e-12)continue;
            for(const auto vertex:{va,vb,vc})
            {
                const auto& embedding=next.surfaceEmbeddings[vertex];
                for(unsigned corner=0;corner<3;++corner)
                    mass[embedding.particles[corner]]+=area*settings.massPerArea/3.0*embedding.weights[corner];
            }
        }
        // 同一源表面积同时传递质量与气动力；薄面代理不能只保留厚壳一侧的受风面积。
        next.aerodynamicAreaScale.reserve(next.particleTriangles.size()/3);
        for(std::size_t t=0;t<next.particleTriangles.size();t+=3)
        {
            double ratio=0;
            for(unsigned corner=0;corner<3;++corner)
            {
                const auto p=next.particleTriangles[t+corner];
                ratio+=mass[p]/proxyMass[p]/3.0;
            }
            if(!std::isfinite(ratio)||ratio<=0||ratio>(std::numeric_limits<float>::max)())
            {error="Cloth source aerodynamic area cannot be transferred to its simulation surface";return false;}
            next.aerodynamicAreaScale.push_back(float(ratio));
        }
    }
    for (std::size_t particle=0;particle<mass.size();++particle)
    {
        const double inverse=1.0/mass[particle];
        if (!std::isfinite(inverse) || inverse>(std::numeric_limits<float>::max)() || inverse<(std::numeric_limits<float>::min)())
        { error="Cloth particle has zero area or invalid mass"; return false; }
        next.cookParticles[particle].w=next.initialWorldParticles[particle].w=float(inverse);
    }
    std::set<std::uint32_t> pinned;
    for (auto vertex:pinnedVertices)
    {
        if (vertex>=source.vertexCount) { error="Cloth pin vertex exceeds the selected mesh"; return false; }
        const auto particle=next.originalToParticle[vertex];
        if (!pinned.insert(particle).second) { error="Cloth pins cannot control the same welded particle twice"; return false; }
        next.pinnedParticles.push_back(particle);
        next.pinnedLocalPositions.push_back(next.restLocalVertices[vertex]);
        next.cookParticles[particle].w=next.initialWorldParticles[particle].w=0;
    }
    for(const auto& [a,b]:sampledEdges)
        if(next.cookParticles[a].w>0 || next.cookParticles[b].w>0)
            next.dynamicEdges.push_back({a,b,glm::distance(glm::vec3(next.cookParticles[a]),glm::vec3(next.cookParticles[b]))});
    if(next.hasSurfaceSkinning)
    {
        const auto count=next.cookParticles.size();
        std::vector<glm::vec3> normals(count,glm::vec3(0));
        std::vector<float> lengths(count,0),areas(count,-1);
        next.surfaceFrameNeighbors.resize(count);next.surfaceFrameTriangles.resize(count);next.restSurfaceFrames.resize(count);
        for(std::uint32_t t=0;t<next.particleTriangles.size();t+=3)
        {
            const auto a=next.particleTriangles[t],b=next.particleTriangles[t+1],c=next.particleTriangles[t+2];
            const auto normal=glm::cross(glm::vec3(next.cookParticles[b]-next.cookParticles[a]),glm::vec3(next.cookParticles[c]-next.cookParticles[a]));
            for(unsigned k=0;k<3;++k)
            {
                const auto p=next.particleTriangles[t+k];normals[p]+=normal;
                if(glm::dot(normal,normal)>areas[p]){areas[p]=glm::dot(normal,normal);next.surfaceFrameTriangles[p]=t;}
                for(unsigned neighbor=1;neighbor<3;++neighbor)
                {
                    const auto q=next.particleTriangles[t+(k+neighbor)%3];const auto edge=glm::vec3(next.cookParticles[q]-next.cookParticles[p]);
                    if(glm::dot(edge,edge)>lengths[p]){lengths[p]=glm::dot(edge,edge);next.surfaceFrameNeighbors[p]=q;}
                }
            }
        }
        for(std::uint32_t p=0;p<count;++p)
        {
            const auto t=next.surfaceFrameTriangles[p];
            const auto a=glm::vec3(next.cookParticles[next.particleTriangles[t]]),b=glm::vec3(next.cookParticles[next.particleTriangles[t+1]]),
                c=glm::vec3(next.cookParticles[next.particleTriangles[t+2]]);
            const auto edge=b-a,normal=glm::normalize(glm::cross(edge,c-a));
            const auto fallback=SurfaceFrame(normal,edge,glm::mat3(1));
            next.restSurfaceFrames[p]=SurfaceFrame(normals[p],glm::vec3(next.cookParticles[next.surfaceFrameNeighbors[p]]-next.cookParticles[p]),fallback);
        }
    }
    output=std::move(next);
    return true;
}

void VansClothSurfacePositions(const VansClothPreparedMesh& mesh,
    const std::vector<glm::vec3>& particles,const glm::mat4& model,
    VansClothSurfaceScratch& scratch,std::vector<glm::vec3>& positions)
{
    positions.resize(mesh.restLocalVertices.size());
    if(mesh.hasSurfaceSkinning)
    {
        scratch.normals.assign(particles.size(),glm::vec3(0));scratch.rotations.resize(particles.size());
        for(std::size_t t=0;t<mesh.particleTriangles.size();t+=3)
        {
            const auto a=mesh.particleTriangles[t],b=mesh.particleTriangles[t+1],c=mesh.particleTriangles[t+2];
            const auto normal=glm::cross(particles[b]-particles[a],particles[c]-particles[a]);
            for(const auto p:{a,b,c})scratch.normals[p]+=normal;
        }
        auto rootRotation=glm::mat3(model);for(unsigned axis=0;axis<3;++axis)rootRotation[axis]/=mesh.initialScale[axis];
        for(std::size_t p=0;p<particles.size();++p)
        {
            const auto t=mesh.surfaceFrameTriangles[p];
            const auto a=particles[mesh.particleTriangles[t]],b=particles[mesh.particleTriangles[t+1]],c=particles[mesh.particleTriangles[t+2]];
            const auto fallback=SurfaceFrame(glm::cross(b-a,c-a),b-a,rootRotation*mesh.restSurfaceFrames[p]);
            const auto current=SurfaceFrame(scratch.normals[p],particles[mesh.surfaceFrameNeighbors[p]]-particles[p],fallback);
            scratch.rotations[p]=current*glm::transpose(mesh.restSurfaceFrames[p]);
        }
    }
    for(std::size_t vertex=0;vertex<positions.size();++vertex)
    {
        const auto& e=mesh.surfaceEmbeddings[vertex];
        if(e.particles[0]==e.particles[1] && e.particles[0]==e.particles[2]){positions[vertex]=particles[e.particles[0]];continue;}
        glm::vec3 position(0);
        // 重心位置随物理面变形；共享旋转只作用于小幅表面残差，避免旋转整段切向跨度引起局部拉伸。
        for(unsigned corner=0;corner<3;++corner)
        {
            const auto p=e.particles[corner];
            position+=(particles[p]+scratch.rotations[p]*e.restOffset)*e.weights[corner];
        }
        positions[vertex]=position;
    }
}

void VansClothRestPositions(const VansClothPreparedMesh& mesh,const glm::mat4& model,
    std::vector<glm::vec3>& positions)
{
    positions.resize(mesh.simulationRestLocalPositions.size());
    for(std::size_t p=0;p<positions.size();++p)
        positions[p]=glm::vec3(model*glm::vec4(mesh.simulationRestLocalPositions[p],1));
}
}
