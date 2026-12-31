#include "VansClothCollision.h"
#include "VansClothContact.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <atomic>
#include <cstdlib>
#include <cstring>

#if FOREST_CLOTH_AVX2
#include <isa_availability.h>
#include "VansClothContactAvx2.h"
#endif

// x86-64 ABI 保证 SSE2 和 XMM 上下文保存。其他架构和显式关闭的构建只用通用代码。
#if FOREST_CLOTH_ENABLE_SIMD && (defined(_M_X64) || (defined(__x86_64__) && defined(__SSE2__))) && !defined(_M_ARM64EC)
#include <emmintrin.h>
#define FOREST_CLOTH_SSE2 1
#else
#define FOREST_CLOTH_SSE2 0
#endif

namespace VansEngine
{
#if FOREST_CLOTH_AVX2
bool Cloth::Batch::Available()
{
    static const bool supported=__check_isa_support(__IA_SUPPORT_VECTOR256,0)!=0;
    return supported;
}
#endif
namespace
{
std::atomic<ClothComputeMode>& RequestedMode()
{
    static std::atomic<ClothComputeMode> mode{[]{
        const char* text=std::getenv("FOREST_CLOTH_COMPUTE_MODE");
        return text && (std::strcmp(text,"Scalar")==0 || std::strcmp(text,"scalar")==0)
            ?ClothComputeMode::Scalar:ClothComputeMode::Auto;
    }()};
    return mode;
}
}

ClothComputeSelection Cloth::SelectCompute(ClothComputeMode mode,bool available)
{
    constexpr bool compiled=FOREST_CLOTH_SSE2!=0;
    if(mode==ClothComputeMode::Scalar)return {mode,compiled,false,"Scalar","explicit request"};
    if(!compiled)return {mode,false,false,"Scalar","kernel excluded or unsupported target"};
    if(!available)return {mode,compiled,false,"Scalar","unavailable CPU or OS"};
#if FOREST_CLOTH_AVX2
    if(Cloth::Batch::Available())return {mode,true,true,"AVX2 + SSE2","CPU and OS vector state available"};
#endif
    return {mode,true,true,"SSE2","x86-64 ABI"};
}

void SetClothComputeMode(ClothComputeMode mode)
{
    RequestedMode().store(mode,std::memory_order_relaxed);
}

ClothComputeSelection GetClothComputeSelection()
{
    return Cloth::SelectCompute(RequestedMode().load(std::memory_order_relaxed),FOREST_CLOTH_SSE2!=0);
}
}


namespace VansEngine::Cloth
{
namespace
{
using Vec=glm::vec3;
using Ids=std::array<Index,4>;
Bounds Merge(const Bounds& a,const Bounds& b){return {glm::min(a.low,b.low),glm::max(a.high,b.high)};}
Bounds Pad(const Bounds& box,float d){return {box.low-Vec(d),box.high+Vec(d)};}
bool Intersects(const Bounds& a,const Bounds& b)
{
    return glm::all(glm::lessThanEqual(a.low,b.high)) && glm::all(glm::lessThanEqual(b.low,a.high));
}

// 中小件在每个轴上按上下界分别建位表，每位对应一个特征。前缀、后缀
// 只排除整个区间在查询盒外的特征，跨越任意多格也不漏项。最后复核精确包围盒。
// 大件保留线性空间的哈希网格，避免对任意规模的场景使用平方扫描。
struct Slabs
{
    using Word=std::uint64_t;
    static constexpr unsigned Bins=96;
    Word* bits=nullptr;
    Index words=0;
    Vec offset{},scale{};
    explicit Slabs(Collision& c,Index features)
    {
        if(features<32 || features>4096)return;
        words=(features+63)/64;
        c.slabs.assign((6*Bins+1)*words,0);
        bits=c.slabs.data();
        Bounds extent=c.boxes.front();
        for(const auto& box:c.boxes)extent=Merge(extent,box);
        offset=extent.low;
        scale=Vec(float(Bins-1))/glm::max(extent.high-offset,Vec(1.e-6f));
    }
    Word* Row(unsigned k,unsigned cell)const{return bits+(k*Bins+cell)*words;}
    unsigned Bin(unsigned axis,float x)const
    {
        const float s=(x-offset[axis])*scale[axis];
        return !(s>0)?0:s>=Bins-1?Bins-1:unsigned(s);
    }
    void Insert(Index id,const Bounds& box,bool moving)
    {
        const auto word=id/64,bit=id%64;
        const Word mask=Word(1)<<bit;
        for(unsigned i=0;i<3;++i)
        {
            Row(i,Bin(i,box.low[i]))[word]|=mask;
            Row(i+3,Bins-1-Bin(i,box.high[i]))[word]|=mask;
        }
        if(moving)Row(6,0)[word]|=mask;
    }
    void Seal()
    {
        if(!bits)return;
        for(unsigned k=0;k<6;++k)for(unsigned j=1;j<Bins;++j)
        {
            Word* row=Row(k,j);
            const Word* previous=Row(k,j-1);
            for(Index i=0;i<words;++i)row[i]|=previous[i];
        }
    }
    static unsigned First(Word mask)
    {
        constexpr auto key=[](Word bit){return (bit*0x03f79d71b4cb0a89ULL)>>58;};
        static constexpr auto index=[key]{
            std::array<unsigned char,64> table{};
            for(unsigned i=0;i<64;++i)table[key(Word(1)<<i)]=static_cast<unsigned char>(i);
            return table;
        }();
        return index[key(mask&(~mask+1))];
    }
    template<class F>void Query(const Bounds& b,bool moving,Index limit,F visit,const Word* exclude)const
    {
        const auto a=Row(0,Bin(0,b.high.x)),d=Row(3,Bins-1-Bin(0,b.low.x));
        const auto e=Row(1,Bin(1,b.high.y)),f=Row(4,Bins-1-Bin(1,b.low.y));
        const auto g=Row(2,Bin(2,b.high.z)),h=Row(5,Bins-1-Bin(2,b.low.z));
        const auto dynamic=Row(6,0);
        for(Index i=0;i*64<limit;++i)
        {
            auto mask=(a[i]&d[i])&(e[i]&f[i])&(g[i]&h[i]);
            if(moving)mask&=dynamic[i];
            if(exclude)mask&=~exclude[i];
            if(limit-i*64<64)mask&=(Word(1)<<(limit-i*64))-1;
            while(mask)
            {
                visit(i*64+First(mask));
                mask&=mask-1;
            }
        }
    }
};

// 保留真实格地址。大跨度对象逐个复核，不截断其包围范围。
struct Grid
{
    Collision& c;
    float inverseCell;
    Index count=0,slots;
    Slabs slabs;
    Grid(Collision& state,float size,Index features):c(state),inverseCell(1/size),slabs(state,features)
    {
        if(slabs.bits)return;
        slots=2*features+1;
        c.head.assign(std::size_t(slots)*2,UINT32_MAX);c.entries.clear();c.large.clear();
        c.visited.assign(features,UINT32_MAX);
    }
    Index Hash(glm::ivec3 p)const
    {
        return ((Index(p.x)*73856093u)^(Index(p.y)*19349663u)^(Index(p.z)*83492791u))%slots;
    }
    template<class F>bool Cells(const Bounds& b,F visit)const
    {
        const Vec lo=glm::floor(b.low*inverseCell),hi=glm::floor(b.high*inverseCell);
        const auto extent=hi-lo+Vec(1);
        if(!(extent.x*extent.y*extent.z<=96) || glm::any(glm::greaterThan(glm::max(glm::abs(hi),glm::abs(lo)),Vec(1.e8f))))
            return false;
        const glm::ivec3 first(lo),last(hi);
        for(int z=first.z;z<=last.z;++z)for(int y=first.y;y<=last.y;++y)for(int x=first.x;x<=last.x;++x)
            visit(glm::ivec3(x,y,z));
        return true;
    }
    // 固定特征只对动态特征产生约束。保留完整链，再串联其可动子序列，
    // 固定面与固定边查询时无需遍历固定点或其他固定边。
    void Insert(const Bounds& box,bool movable)
    {
        const Index id=count++;
        if(slabs.bits){slabs.Insert(id,box,movable);return;}
        if(!Cells(box,[&](glm::ivec3 cell){
            const auto k=Hash(cell);
            auto& h=c.head[k];auto& dynamic=c.head[k+slots];
            c.entries.push_back({cell,id,h,dynamic});h=Index(c.entries.size()-1);
            if(movable)dynamic=h;
        }))c.large.push_back(id);
    }
    template<class F>void Query(const Bounds& b,Index stamp,F visit,bool movableOnly=false,Index limit=UINT32_MAX,
        const Slabs::Word* exclude=nullptr)
    {
        if(slabs.bits){slabs.Query(b,movableOnly,std::min(limit,count),visit,exclude);return;}
        if(!Cells(b,[&](glm::ivec3 cell){
            for(Index i=c.head[Hash(cell)+(movableOnly?slots:0)];i!=UINT32_MAX;
                i=movableOnly?c.entries[i].dynamicNext:c.entries[i].next)
            {
                const auto& e=c.entries[i];
                if(e.cell==cell && c.visited[e.feature]!=stamp){c.visited[e.feature]=stamp;visit(e.feature);}
            }
        }))
        {for(Index i=0;i<count;++i)visit(i);return;}
        for(auto id:c.large)visit(id);
    }
};

struct Query
{
    Collision& c;
    const VansClothPreparedMesh& mesh;
    const VansClothTopology& t;
    const std::vector<float>& w;
    const Points& x0;
    const Points& x;
    VansClothDiagnostics& d;
    std::string& error;
    bool correction;
    bool ok=true;

    Vec Rest(Index p)const{return Vec(mesh.cookParticles[p]);}

    // 多个面和边可在同一端点产生相同的法向与摩擦。按实际非零支撑归属，
    // 只合并本次查询内完全等价的响应。不同时间、方向或间距仍须独立求解。
    void AddContact(Contact& contact)
    {
        const auto& ids=contact.points;
        Index root=UINT32_MAX;
        unsigned count=0;
        for(int k=0;k<4;++k)if(contact.weights[k]!=0){root=std::min(root,ids[k]);++count;}
        if(count==4){c.active.push_back(contact);return;}
        if(!count)return;
        if(c.contactHead.empty())c.contactHead.assign(w.size(),UINT32_MAX);
        auto& head=c.contactHead[root];
        for(auto j=head;j!=UINT32_MAX;j=c.active[j].next)
        {
            const auto& q=c.active[j];
            if(q.target!=contact.target || q.time!=contact.time || q.offset!=contact.offset || q.travel!=contact.travel)continue;
            const float sign=q.normal==contact.normal?1.f:-1.f;
            if(q.normal!=contact.normal*sign)continue;
            unsigned matches=0,support=0;
            for(int a=0;a<4;++a)if(q.weights[a]!=0)
            {
                ++support;
                for(int b=0;b<4;++b)
                    if(q.points[a]==ids[b] && q.weights[a]==sign*contact.weights[b]){++matches;break;}
            }
            if(support==count && matches==count)return;
        }
        contact.next=head;head=Index(c.active.size());
        c.active.push_back(contact);
    }
    void ContactPair(Pair kind,const Ids& ids,int count,float target,Index a=UINT32_MAX,Index b=UINT32_MAX)
    {
        if(!ok)return;
        const bool self=a==UINT32_MAX;
        ++d.candidatePairs;
        Features start{},end{};
        for(int k=0;k<count;++k)
        {
            start[k]=glm::dvec4(x0.Get(ids[k]),0);
            end[k]=glm::dvec4(x.Get(ids[k]),0);
        }
        if(!self)
        {
            start[count]=c.from[a];end[count]=c.to[a];
            start[count+1]=c.from[b];end[count+1]=c.to[b];
        }

        Impact hit;
        ++d.continuousTests;
        auto status=Sweep(kind,start,end,target,hit);
        if(status==SweepResult::Clear)return;
        if(status==SweepResult::Indeterminate)
        {
            const auto at=Closest(kind,start,target);
            if(self && at.gap+target<1.e-10)
            {
                // 零厚度的重合初态无有效侧向。只接受在静止几何上也已重合的特征。
                if(target<1.e-10f)return;
            }
            ok=false;error="Unresolved swept contact at "+std::to_string(ids[0])+" / "+std::to_string(ids[1])+
                " / "+std::to_string(ids[2])+" / "+std::to_string(ids[3])+" kind="+std::to_string(int(kind))+
                " gap="+std::to_string(at.gap)+" target="+std::to_string(target);
            return;
        }
        const auto submit=[&]{
            Contact contact;
            contact.points=ids;contact.normal=Vec(hit.normal);
            contact.target=target;contact.time=hit.time;
            for(int j=0;j<count;++j)contact.weights[j]=float(hit.closest.weights[j]);
            if(!self)
            {
                const float s=float(-hit.closest.weights[count+1]);
                const auto old=glm::mix(c.from[a],c.from[b],s),now=glm::mix(c.to[a],c.to[b],s);
                contact.offset=Vec(now);contact.travel=Vec(now-old);contact.target+=now.w;
            }
            Vec current=-contact.offset;
            float movable=0;
            for(int k=0;k<count;++k)
            {
                current+=x.Get(ids[k])*contact.weights[k];
                movable+=std::abs(contact.weights[k])*w[ids[k]];
            }
            if(!(movable>0 && glm::dot(current,contact.normal)<contact.target))return false;
            AddContact(contact);
            return true;
        };
        if(submit() || self || (a==b && count==1))return;
        // 首次命中的支撑已经离开，另一端或面内的最近点仍可能在终点穿入。
        // 优先复用扫掠法线排除整组支撑，其余才重求一次完整最近点。
        const auto plane=[&](int j){return glm::dot(hit.normal,glm::dvec3(end[j]))+end[j].w+target;};
        const double bound=std::max(plane(count),plane(count+1));
        for(int i=0;i<count;++i)if(glm::dot(hit.normal,glm::dvec3(end[i]))<bound)
        {
            const auto last=Closest(kind,end,target);
            if(last.gap<0)
            {
                hit.closest=last;hit.time=1;
                if(glm::dot(last.delta,last.delta)>0)hit.normal=glm::normalize(last.delta);
                submit();
            }
            break;
        }
    }

    void External(Index a,Index b,float thickness)
    {
        const auto box=[&](Index i){return Pad(Merge({Vec(c.from[i]),Vec(c.from[i])},{Vec(c.to[i]),Vec(c.to[i])}),
            std::max(c.from[i].w,c.to[i].w)+thickness);};
        const auto range=Merge(box(a),box(b));
        // 轴向参数固定时，|点 - 球心|² - 半径² 随时间为二次函数。
        // 两个端点的最小值减去 1/4 最大相对行程平方，保守覆盖中间时刻。
        // 每点只算一次，边、面共享。任一支撑无正余量时仍走完整扫掠。
        auto& margin=c.shapeMargin;
        margin.assign(w.size(),-1.);
        const auto bound=[&](Index p){
            if(margin[p]>=0)return margin[p];
            const glm::dvec3 lo(x0.Get(p)),hi(x.Get(p));
            const auto sample=[&](glm::dvec3 pos,glm::dvec4 u,glm::dvec4 v){
                const auto point=pos-glm::dvec3(u),axis=glm::dvec3(v)-glm::dvec3(u);
                const double radius=u.w+thickness,dr=v.w-u.w;
                const double k=glm::dot(axis,axis)-dr*dr;
                const double d=glm::dot(point,axis)+radius*dr;
                const double s=k>0?std::clamp(d/k,0.,1.):(dr>0?1.:0.);
                const auto q=point-axis*s;
                const double r=radius+s*dr;
                return glm::dot(q,q)-r*r-1.e-9*(1+glm::dot(point,point)+glm::dot(axis,axis)+r*r);
            };
            const auto travel=[&](Index id){
                const auto d=(hi-lo)-(glm::dvec3(c.to[id])-glm::dvec3(c.from[id]));
                return glm::dot(d,d);
            };
            const double start=sample(lo,c.from[a],c.from[b]),end=sample(hi,c.to[a],c.to[b]);
            return margin[p]=std::max(0.,std::min(start,end)-.25*std::max(travel(a),travel(b)));
        };
        // 任意重心组合的平方余量等于各点余量的加权和减去
        // Σ(i<j) λᵢλⱼ |xᵢ-xⱼ|²。每条边由两端余量之和覆盖即可排除整面。
        const auto separated=[&](Index i,Index j,double m,double n){
            if(m<=0 || n<=0)return false;
            const auto u=x0.Get(i)-x0.Get(j),v=x.Get(i)-x.Get(j);
            return 1.00001*std::max(glm::dot(u,u),glm::dot(v,v))<m+n;
        };
        for(auto p:t.freePoints)if((!correction || c.changed[p]) && Intersects(range,c.boxes[p]) && bound(p)==0)
            ContactPair(Pair::PointCapsule,{p},1,thickness,a,b);
        for(auto edge:t.edges)if((!correction || c.changed[edge.a] || c.changed[edge.b]) && w[edge.a]+w[edge.b]>0 &&
            Intersects(range,Merge(c.boxes[edge.a],c.boxes[edge.b])) &&
            !separated(edge.a,edge.b,bound(edge.a),bound(edge.b)))
            ContactPair(Pair::EdgeCapsule,{edge.a,edge.b},2,thickness,a,b);
        for(const auto& tri:t.strains)
        {
            const auto [i,j,k]=tri.points;
            if(correction && !(c.changed[i]|c.changed[j]|c.changed[k]))continue;
            if(!Intersects(range,Merge(c.boxes[i],Merge(c.boxes[j],c.boxes[k]))))continue;
            const double mi=bound(i),mj=bound(j),mk=bound(k);
            if(separated(i,j,mi,mj) && separated(j,k,mj,mk) && separated(k,i,mk,mi))continue;
            ContactPair(Pair::FaceCapsule,{i,j,k},3,thickness,a,b);
        }
    }

    void Particles(Index i,Index j,float distance)
    {
        ++d.candidatePairs;
        if(correction && !(c.changed[i]|c.changed[j]))return;
        const auto r=x0.Get(i)-x0.Get(j),end=x.Get(i)-x.Get(j),v=end-r;
        const float speed2=glm::dot(v,v);
        const float time=speed2>0?glm::clamp(-glm::dot(r,v)/speed2,0.f,1.f):0;
        const auto delta=r+v*time;
        if(glm::dot(delta,delta)>=distance*distance)return;
        const auto entry=glm::dot(r,r)>distance*distance?std::max(0.f,time-std::sqrt(
            std::max(0.f,(distance*distance-glm::dot(delta,delta))/speed2))):0.f;
        const auto separation=r+v*entry;
        Contact q;q.points={i,j};q.weights={1,-1,0,0};q.target=distance;q.time=entry;
        q.normal=glm::normalize(glm::dot(separation,separation)>0?separation:Rest(i)-Rest(j));
        if(glm::dot(end,q.normal)>=distance)return;
        // 单岛按无序粒子对唯一枚举。只有跨岛几何接触可能重复产生相同的端点响应。
        if(t.component.empty())c.active.push_back(q);
        else AddContact(q);
    }

    // 跨岛几何保护与粒子命中无关。只在独立面片或游离点之间检测，
    // 防止长边中段、运动固定面和面心穿越被端点距离过滤。
    template<Pair kind>
    void Between(const Ids& ids,float distance)
    {
        if(correction && !(c.changed[ids[0]]|c.changed[ids[1]]|c.changed[ids[2]]|c.changed[ids[3]]))return;
        Features rest{};
        for(int k=0;k<4;++k)rest[k]=glm::dvec4(Rest(ids[k]),0);
        const auto spacing=Closest(kind,rest,0).gap;
        const auto target=spacing<distance?float(.95*spacing):distance;
        ContactPair(kind,ids,4,target);
    }

    void Self(float distance,std::optional<Grid>& points,float growth)
    {
        const auto n=Index(w.size());
        // 单岛的粒子网格一次建好。复查用所有修正相对原包围盒的扩张上界，
        // 仅从被修正的点发起查询，两端都移动时仍只处理一次。
        const bool reuse=correction && t.component.empty();
        if(!reuse)
        {
            auto& grid=points.emplace(c,distance,n);
            for(Index i=0;i<n;++i)grid.Insert(c.boxes[i],w[i]>0);
            grid.slabs.Seal();
        }
        else if(!points->slabs.bits)std::fill(c.visited.begin(),c.visited.end(),UINT32_MAX);
        auto& grid=*points;
        const float search=distance+4*std::numeric_limits<float>::epsilon()*std::max(distance,1.f);
        const auto first=c.active.size();
        for(Index row=0;row<t.freePoints.size();++row)
        {
            const auto i=t.freePoints[row];
            if(reuse && !c.changed[i])continue;
            const auto* exclude=c.excluded.empty()?nullptr:c.excluded.data()+row*grid.slabs.words;
            const auto range=Pad(c.boxes[i],search);
            grid.Query(reuse?Pad(range,growth):range,i,[&](Index j){
                // 位表与散列的结果已经保守覆盖扫掠盒。粒子解析检测直接排除格内假阳性。
                if(j<=i && w[j]>0 && (!reuse || c.changed[j]))return;
                if(!exclude)
                {
                    const auto rest=Rest(i)-Rest(j);
                    if(glm::dot(rest,rest)<distance*distance)return;
                }
                if(j<i && w[j]>0)Particles(j,i,distance);
                else Particles(i,j,distance);
            },false,n,exclude);
        }
        // 保持原先按可动点编号、邻点编号的顺序，避免改变连续接触的投影结果。
        if(reuse && grid.slabs.bits && c.active.size()>first+1)
            std::sort(c.active.begin()+first,c.active.end(),[](const Contact& a,const Contact& b){
                return a.points<b.points;
            });
        if(t.component.empty())return;
        const auto& faces=mesh.particleTriangles;
        for(Index f=0;f<faces.size();f+=3)
        {
            const auto a=faces[f],b=faces[f+1],p=faces[f+2];
            const auto range=Pad(Merge(c.boxes[a],Merge(c.boxes[b],c.boxes[p])),search);
            grid.Query(range,n+f/3,[&](Index i){
                if(t.component[i]!=t.component[a] && w[i]+w[a]+w[b]+w[p]>0 && Intersects(range,c.boxes[i]))
                    Between<Pair::PointFace>({i,a,b,p},distance);
            },w[a]+w[b]+w[p]==0);
        }
        const auto count=Index(t.edges.size());
        c.edgeBoxes.resize(count);
        Grid edges(c,distance,count);
        for(Index i=0;i<count;++i)
        {
            const auto& a=t.edges[i];
            c.edgeBoxes[i]=Merge(c.boxes[a.a],c.boxes[a.b]);
            edges.Insert(c.edgeBoxes[i],w[a.a]+w[a.b]>0);
        }
        edges.slabs.Seal();
        for(Index i=0;i<count;++i)
        {
            const auto& a=t.edges[i];
            const auto range=Pad(c.edgeBoxes[i],search);
            const bool fixed=w[a.a]+w[a.b]==0;
            edges.Query(range,i,[&](Index j){
                const auto& b=t.edges[j];
                if(j>=i || t.component[a.a]==t.component[b.a] || (fixed && w[b.a]+w[b.b]==0))return;
                if(Intersects(range,c.edgeBoxes[j]))Between<Pair::EdgeEdge>({a.a,a.b,b.a,b.b},distance);
            },fixed,i);
        }
    }
};

// 只在相邻折层压缩时产生一次法向修正。避免对没有压缩的折层计算法向和除法。
void SupportFolds(const std::vector<Collision::Fold>& folds,const Points& before,
    const std::vector<float>& w,Points& x,VansClothDiagnostics& d,bool simd,float friction)
{
    for(const auto& f:folds)
    {
        const auto& p=f.points;
        const auto sum=[&](const Points& y){
            return y.Get(p[0])*f.weights.x+y.Get(p[1])*f.weights.y+
                y.Get(p[2])*f.weights.z+y.Get(p[3])*f.weights.w;
        };
        Vec a,b;
#if FOREST_CLOTH_SSE2
        if(simd)
        {
            // 前后位置共用四个权重，三个坐标在独立道内归约，保持标量加法次序。
            const auto blend=[&](const Points& y){
                const auto term=[&](int k){
                    const auto q=p[k];
                    return _mm_mul_ps(_mm_setr_ps(y.x[q],y.y[q],y.z[q],0),_mm_set1_ps(f.weights[k]));};
                const auto r=_mm_add_ps(_mm_add_ps(_mm_add_ps(term(0),term(1)),term(2)),term(3));
                alignas(16) float v[4];_mm_store_ps(v,r);
                return Vec(v[0],v[1],v[2]);
            };
            a=blend(before);b=blend(x);
        }
        else
#endif
        {a=sum(before);b=sum(x);}
        const auto length2=glm::dot(a,a);
        if(!(length2>0))continue;
        const float gap=glm::dot(a,b);
        if(gap>=0 && gap*gap>length2*f.clearance*f.clearance)continue;
        const auto normal=a/std::sqrt(length2);
        const auto missing=f.clearance-glm::dot(normal,b);
        if(missing<=0)continue;
        auto impulse=normal*(missing/f.mass);
        if(friction>0)
        {
            auto slip=b-a;
            slip-=normal*glm::dot(slip,normal);
            const float distance=glm::length(slip);
            if(distance>0)impulse-=slip*(std::min(1.f,friction*missing/distance)/f.mass);
        }
        for(int k=0;k<4;++k)if(w[p[k]]>0)
            x.Add(p[k],impulse*(w[p[k]]*f.weights[k]));
        ++d.contacts;
    }
}

// 对稀疏双层上的粒子仅保留一个相对面。以该面当前法线判断层序，
// 支撑点沿用静止重心。单次法向投影不超过有效直径，避免高速或侧移后错误牵拉。
void SupportLayers(const std::vector<Collision::Fold>& layers,const std::vector<float>& w,
    Points& x,VansClothDiagnostics& d)
{
    for(const auto& f:layers)
    {
        const auto& p=f.points;
        const auto a=x.Get(p[1]),ab=x.Get(p[2])-a,ac=x.Get(p[3])-a,ap=x.Get(p[0])-a;
        auto normal=glm::cross(ab,ac);
        if(f.clearance<0)normal=-normal;
        const float gap=glm::dot(normal,ap),square=glm::dot(normal,normal);
        const float margin=std::abs(f.clearance);
        if((gap>0 && gap*gap>=square*margin*margin) || !(square>1.e-15f))continue;
        const float length=std::sqrt(square),depth=gap/length;
        if(depth< -4*margin)continue;
        const auto drift=ap+ab*f.weights.z+ac*f.weights.w;
        if(glm::dot(drift,drift)>4*std::max(glm::dot(ab,ab),glm::dot(ac,ac)))continue;
        const auto impulse=normal*(std::min(margin,margin-depth)/(length*f.mass));
        x.Add(p[0],impulse*w[p[0]]);
        for(int k=1;k<4;++k)if(w[p[k]]>0)x.Add(p[k],impulse*(w[p[k]]*f.weights[k]));
        ++d.contacts;
    }
}

// 首遍只访问材料边，只有越过弹性区的边才开方和写回。后续扫描在收敛时结束。
// 不限制压缩，不改固定点。施加接触前做完，以完整修正后的轨迹执行连续检测。
void LimitExtension(const VansClothPreparedMesh& mesh,const std::vector<float>& w,Points& x,float strength)
{
    // 急转时少数挂点邻边可能仍在传递张力。只投影超限边，
    // 直接驱动的角色片在最大拉伸回落后不再补扫。
    const int budget=mesh.hasSurfaceSkinning?3:12;
    for(int pass=0;pass<budget;++pass)
    {
        bool changed=false,highStrain=false;
        for(const auto& edge:mesh.dynamicEdges)
        {
            const auto a=edge.a,b=edge.b;
            const auto delta=x.Get(a)-x.Get(b);
            const float square=glm::dot(delta,delta),limit=edge.restLength*1.04f;
            if(square<=limit*limit)continue;
            highStrain|=square>1.09f*1.09f*edge.restLength*edge.restLength;
            const auto impulse=delta*(strength*(1-limit/std::sqrt(square))/(w[a]+w[b]));
            if(w[a]>0)x.Add(a,-w[a]*impulse);
            if(w[b]>0)x.Add(b, w[b]*impulse);
            changed=true;
        }
        if(!changed || (pass>=2 && !highStrain))break;
    }
}
}

// 仅保留两个特征内部真正相对的支撑。近端点的重复支撑不进入材料表。
// 这是静止折层防压缩约束；两层可自由分开，伸长时不施加吸引力。
void Collision::PrepareFolds(const VansClothPreparedMesh& mesh,const VansClothTopology& t,
    const std::vector<float>& w,float distance)
{
    folds.clear();layers.clear();pinLayers.clear();
    excluded.clear();
    if(!(distance>0) || !mesh.hasSurfaceSkinning || t.freePoints.empty())return;
    // 常见环境布片预留一小批接触与修正标记，密集接触仍按需增长。
    active.reserve(std::min<std::size_t>(64,w.size()));
    changed.reserve(w.size());
    // 位表行只对应可动点。静止间距严格小于有效直径的对在取出索引前排除。
    // 限制烘焙规模。更大网格仍按需计算同一个距离判据。
    if(w.size()>=64 && w.size()<=1024)
    {
        const auto words=(w.size()+63)/64;
        excluded.assign(words*t.freePoints.size(),0);
        for(Index row=0;row<t.freePoints.size();++row)
        {
            const auto point=Vec(mesh.cookParticles[t.freePoints[row]]);
            for(Index j=0;j<w.size();++j)
            {
                const auto delta=point-Vec(mesh.cookParticles[j]);
                if(glm::dot(delta,delta)<distance*distance)
                    excluded[words*row+j/64]|=Slabs::Word(1)<<(j%64);
            }
        }
    }
    const bool sparse=t.transfers.empty();
    std::vector<float> closest(sparse?w.size():0,(std::numeric_limits<float>::max)());
    std::vector<Fold> opposite(closest.size());
    float reach=distance;
    const auto keep=[&](Pair kind,Ids ids){
        Features shape{};
        for(int k=0;k<4;++k)shape[k]=glm::dvec4(Vec(mesh.cookParticles[ids[k]]),0);
        const auto contact=Closest(kind,shape,0);
        if(contact.gap<1.e-6 || contact.gap>reach)return;
        const bool layer=contact.gap>distance;
        if(layer && (kind!=Pair::PointFace || !sparse || !w[ids[0]] ||
            contact.gap<2*distance || contact.gap>=closest[ids[0]]))return;
        Fold fold{ids,{},float(.95*contact.gap),0};
        for(int k=0;k<4;++k)
        {
            const auto b=contact.weights[k];
            if(std::abs(b)<=(layer?1.e-5:1.e-6))return;
            fold.weights[k]=float(b);
            fold.mass+=w[ids[k]]*fold.weights[k]*fold.weights[k];
        }
        if(!(fold.mass>0))return;
        // 三个固定端定义挂边的方向。第四端权重很小时，仅靠最近点修正容易滑到另一侧。
        if(sparse && kind==Pair::EdgeEdge)
        {
            int k=-1;
            for(int i=0;i<4;++i)if(w[ids[i]]>0){if(k>=0){k=-1;break;}k=i;}
            if(k>=0 && std::abs(fold.weights[k])<=.125f)
            {
                const Index p=ids[k],anchor=ids[k^1],a=ids[k^2],b=ids[k^3];
                const auto u=Vec(shape[k^2]-shape[k^1]),v=Vec(shape[k^3]-shape[k^1]);
                const auto normal=glm::cross(u,v);
                const float l=glm::length(normal);
                if(l>1.e-9f && std::min(glm::dot(u,u),glm::dot(v,v))<distance*distance)
                {
                    const float h=glm::dot(normal,Vec(shape[k]-shape[k^1]))/l;
                    if(std::abs(h)>.25f*distance)
                    {
                        const float d=glm::clamp(h*.08f,-distance,distance);
                        pinLayers.push_back({{p,anchor,a,b},{1,-1,0,0},d,w[p]});
                    }
                }
            }
        }
        if(!layer){folds.push_back(fold);return;}
        const auto a=Vec(shape[1]);
        const auto normal=glm::cross(Vec(shape[2])-a,Vec(shape[3])-a);
        fold.clearance=glm::dot(Vec(shape[0])-a,normal)<0?-distance:distance;
        closest[ids[0]]=float(contact.gap);
        opposite[ids[0]]=fold;
    };
    const auto n=Index(w.size());
    boxes.resize(n);
    for(Index i=0;i<n;++i)boxes[i]={Vec(mesh.cookParticles[i]),Vec(mesh.cookParticles[i])};
    const auto& tri=mesh.particleTriangles;
    Grid points(*this,distance,n);
    for(Index i=0;i<n;++i)points.Insert(boxes[i],w[i]>0);
    points.slabs.Seal();
    for(Index f=0;f<tri.size();f+=3)
    {
        const auto a=tri[f],b=tri[f+1],p=tri[f+2];
        reach=distance;
        if(sparse)
        {
            const auto ab=boxes[a].low-boxes[b].low,bc=boxes[b].low-boxes[p].low;
            const auto ca=boxes[p].low-boxes[a].low;
            const float span=std::sqrt(std::max({glm::dot(ab,ab),glm::dot(bc,bc),glm::dot(ca,ca)}));
            if(span>4*distance)reach=1.6f*span;
        }
        const auto range=Pad(Merge(boxes[a],Merge(boxes[b],boxes[p])),reach);
        points.Query(range,f/3,[&](Index i){
            if(i!=a && i!=b && i!=p && w[i]+w[a]+w[b]+w[p]>0 && Intersects(range,boxes[i]))
                keep(Pair::PointFace,{i,a,b,p});
        },w[a]+w[b]+w[p]==0);
    }
    for(const auto& f:opposite)if(f.mass>0)layers.push_back(f);
    reach=distance;
    const auto count=Index(t.edges.size());
    std::vector<Bounds> rest(count);
    Grid edges(*this,distance,count);
    for(Index i=0;i<count;++i)
    {
        const auto& e=t.edges[i];
        rest[i]=Merge(boxes[e.a],boxes[e.b]);
        edges.Insert(rest[i],w[e.a]+w[e.b]>0);
    }
    edges.slabs.Seal();
    for(Index i=0;i<count;++i)
    {
        const auto& a=t.edges[i];
        const auto range=Pad(rest[i],distance);
        edges.Query(range,i,[&](Index j){
            if(j<=i || !Intersects(range,rest[j]))return;
            const auto& b=t.edges[j];
            if(a.a==b.a || a.a==b.b || a.b==b.a || a.b==b.b || w[a.a]+w[a.b]+w[b.a]+w[b.b]==0)return;
            keep(Pair::EdgeEdge,{a.a,a.b,b.a,b.b});
        },w[a.a]+w[a.b]==0);
    }
}
bool Collision::Resolve(const VansClothPreparedMesh& mesh,const VansClothTopology& topology,
    const VansClothSettings& settings,const std::vector<float>& w,
    const std::vector<Index>& capsules,const Points& before,Points& x,
    float dt,VansClothDiagnostics& diagnostics,std::string& error)
{
    const bool self=settings.selfCollisionDistance>0;
    if(self && dt>0)
    {
        SupportFolds(folds,before,w,x,diagnostics,useSimd,settings.friction);
        SupportLayers(layers,w,x,diagnostics);
    }
    const bool directContact=!mesh.hasSurfaceSkinning && !from.empty() && settings.stretchStiffness>0;
    if(dt>0 && (directContact || (mesh.hasSurfaceSkinning && from.empty() && settings.stretchStiffness>0)))
        LimitExtension(mesh,w,x,settings.stretchStiffness);
    if(self && dt>0)SupportLayers(pinLayers,w,x,diagnostics);
    if(!self && from.empty())return true;
    // 胶囊推开布料或展示态挂点追随当前骨骼时，邻边可能重新受拉。
    // 只在残差较大时交替修正，最后一次仍须从原位重查完整扫掠。
    for(int pass=0;;++pass)
    {
        if(!ResolveContacts(mesh,topology,settings,w,capsules,before,x,diagnostics,error))return false;
        if(!directContact || pass==8)return true;
        // 急转时，移动的胶囊可能在前三次修正后再次拉紧挂点邻边。
        // 后续仅处理仍接近极限的布片，普通接触保持原收敛条件。
        const float limit=pass<3?1.12f:1.20f;
        const auto strained=[&](const auto& edge){
            const auto v=x.Get(edge.a)-x.Get(edge.b);
            return glm::dot(v,v)>limit*limit*edge.restLength*edge.restLength;
        };
        if(std::none_of(mesh.dynamicEdges.begin(),mesh.dynamicEdges.end(),strained))return true;
        LimitExtension(mesh,w,x,settings.stretchStiffness);
    }
}

bool Collision::ResolveContacts(const VansClothPreparedMesh& mesh,const VansClothTopology& topology,
    const VansClothSettings& settings,const std::vector<float>& w,
    const std::vector<Index>& capsules,const Points& before,Points& x,
    VansClothDiagnostics& diagnostics,std::string& error)
{
    active.clear();
    const bool self=settings.selfCollisionDistance>0;
    boxes.resize(w.size());
    // 修正后重新检验完整线段。投影将特征带到旧候选范围外时重新查找。
    std::optional<Grid> points;
    float growth=0;
    for(unsigned round=0;;++round)
    {
        const auto first=active.size();
        float expansion=0;
        for(Index i=0;i<w.size();++i)
        {
            if(round && !changed[i])continue;
            const auto a=before.Get(i),b=x.Get(i);
            const Bounds box{glm::min(a,b),glm::max(a,b)};
            if(round)
            {
                const auto delta=glm::max(boxes[i].low-box.low,box.high-boxes[i].high);
                expansion=std::max({expansion,delta.x,delta.y,delta.z});
            }
            boxes[i]=box;
        }
        growth+=expansion+4*std::numeric_limits<float>::epsilon()*std::max(1.f,expansion);
        Query query{*this,mesh,topology,w,before,x,diagnostics,error,round!=0};
        contactHead.clear();
        if(self)
        {
            query.Self(settings.selfCollisionDistance+2*mesh.surfaceEnvelope,points,growth);
        }
        const auto thickness=settings.thickness+mesh.surfaceEnvelope;
        for(Index i=0;i<from.size();++i)
            if(std::find(capsules.begin(),capsules.end(),i)==capsules.end())query.External(i,i,thickness);
        for(Index i=0;i<capsules.size();i+=2)query.External(capsules[i],capsules[i+1],thickness);
        if(!query.ok)return false;
        bool settled=first==active.size();
        if(round>0 && !settled)
        {
            float worst=0;
            const Contact* failed=nullptr;
            for(std::size_t index=first;index<active.size();++index)
            {
                const auto& q=active[index];
                Vec delta=-q.offset;
                for(int k=0;k<4;++k)if(q.weights[k]!=0)delta+=x.Get(q.points[k])*q.weights[k];
                const float gap=glm::dot(delta,q.normal)-q.target;
                worst=std::min(worst,gap);
                if(gap < -std::min(1.e-5f,.1f*q.target))failed=&q;
            }
            if(!failed)
            {
                diagnostics.minimumGap=std::min(diagnostics.minimumGap,worst);
                settled=true;
            }
            // 胶囊沿薄层滑动时最近点会从边移动到面内。仅在仍有误差时
            // 继续重建接触，固定自碰撞上限和分离容差不变。
            else if(round==(from.empty()?8u:16u))
            {
                error="Cloth contact unresolved at "+std::to_string(failed->points[0])+
                    " / "+std::to_string(failed->points[1])+" / "+std::to_string(failed->points[2])+
                    " / "+std::to_string(failed->points[3])+" gap="+std::to_string(worst)+
                    " target="+std::to_string(failed->target);
                return false;
            }
        }
        if(settled)return true;
        diagnostics.contacts+=Index(active.size()-first);
        changed.assign(w.size(),0);
        // 接触半空间在一次修正中保持不变。每个接触只求一次有效逆质量。
        for(std::size_t index=first;index<active.size();++index)
        {
            auto& q=active[index];
            for(unsigned k=0;k<4;++k)
            {
                q.mass+=w[q.points[k]]*q.weights[k]*q.weights[k];
                // 连没有产生可表示位移的活跃约束也要再次检验。
                if(w[q.points[k]]>0 && q.weights[k]!=0)changed[q.points[k]]=1;
            }
        }
        // 校正过程中保留已激活的半空间，以免相向的接触轮流覆盖。
        for(unsigned pass=0;pass<(round==0?3u:96u);++pass)
        {
            ++diagnostics.contactIterations;
            float maximumViolation=0;
            for(auto& q:active)
            {
                const auto mass=q.mass;
                if(!(mass>0))continue;
                // 摩擦盘投影完成后，复查仅补法向冲量。此时无需再读上一姿态和计算滑移。
                if(round>0)
                {
                    const auto [a,b,c,d]=q.points;
                    const auto delta=-q.offset+x.Get(a)*q.weights.x+x.Get(b)*q.weights.y+
                        x.Get(c)*q.weights.z+x.Get(d)*q.weights.w;
                    const auto gap=glm::dot(q.normal,delta)-q.target;
                    if(gap>=0)continue;
                    maximumViolation=std::max(maximumViolation,-gap);
                    const auto correction=q.normal*(-gap/mass);
                    for(int k=0;k<4;++k)if(q.weights[k]!=0 && w[q.points[k]]>0)
                    {
                        changed[q.points[k]]=1;
                        x.Add(q.points[k],correction*(w[q.points[k]]*q.weights[k]));
                    }
                    continue;
                }
                Vec delta=-q.offset,travel=-q.travel;
                for(int k=0;k<4;++k)if(q.weights[k]!=0)
                {
                    const auto p=q.points[k];
                    const auto b=q.weights[k];
                    delta+=x.Get(p)*b;
                    travel+=(x.Get(p)-before.Get(p))*b;
                }
                const auto gap=glm::dot(q.normal,delta)-q.target;
                const auto dl=std::max(-q.lambda,-gap/mass);
                q.lambda+=dl;
                const auto slip=travel-q.normal*glm::dot(q.normal,travel);
                auto friction=q.tangent-slip/mass;
                const float limit=settings.friction*q.lambda;
                const float length=glm::length(friction);
                if(length>limit)friction*=limit/length;
                const auto impulse=q.normal*dl+(friction-q.tangent);
                q.tangent=friction;
                for(int k=0;k<4;++k)if(q.weights[k]!=0)
                {
                    const auto p=q.points[k];
                    if(w[p]>0)x.Add(p,impulse*(w[p]*q.weights[k]));
                }
            }
            if(round>0 && maximumViolation<1.e-6f)break;
        }
    }
}

std::uint64_t Collision::Bytes() const
{
    return (head.capacity()+visited.capacity()+large.capacity())*sizeof(Index)+entries.capacity()*sizeof(GridEntry)+
        (slabs.capacity()+excluded.capacity())*sizeof(std::uint64_t)+(boxes.capacity()+edgeBoxes.capacity())*sizeof(Bounds)+
        contactHead.capacity()*sizeof(Index)+changed.capacity()+active.capacity()*sizeof(Contact)+
        shapeMargin.capacity()*sizeof(double)+
        (from.capacity()+to.capacity())*sizeof(glm::vec4)+(folds.capacity()+layers.capacity()+pinLayers.capacity())*sizeof(Fold);
}
}
