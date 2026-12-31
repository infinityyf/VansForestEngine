#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// 离线检验最终高模。独立于布料的网格、距离算法和宽相。只统计有严格
// 正负两侧、交线具有正长度的帧端穿越。共面、接触和帧间轨迹另行检测。
namespace ClothTraceAudit
{
using Vec=glm::dvec3;
using Face=std::array<unsigned,3>;
using Json=nlohmann::json;
using Path=std::filesystem::path;
using Pair=std::pair<unsigned,unsigned>;
constexpr double Epsilon=1.e-6;
struct Triangle
{
    Vec vertex[3],normal,lo,hi;
    void Set(const std::vector<Vec>& x,const Face& ids)
    {
        for(int i=0;i<3;++i)vertex[i]=x[ids[i]];
        const auto n=glm::cross(vertex[1]-vertex[0],vertex[2]-vertex[0]);
        const double length=glm::length(n);
        if(!std::isfinite(length))throw std::runtime_error("Non-finite surface");
        normal=length>1.e-15?n/length:Vec(0.);
        lo=glm::min(vertex[0],glm::min(vertex[1],vertex[2]));
        hi=glm::max(vertex[0],glm::max(vertex[1],vertex[2]));
    }

    bool Cut(const Triangle& plane,Vec& h)const
    {
        for(int i=0;i<3;++i)h[i]=glm::dot(vertex[i]-plane.vertex[0],plane.normal);
        return std::min({h.x,h.y,h.z})<-Epsilon && std::max({h.x,h.y,h.z})>Epsilon;
    }

    glm::dvec2 Section(Vec h,Vec axis)const
    {
        double low=1.e30,high=-low;
        for(int i=0,j=2;i<3;j=i++)
        {
            if(h[i]*h[j]>0)continue;
            const double q=glm::dot((vertex[i]*h[j]-vertex[j]*h[i])/(h[j]-h[i]),axis);
            low=std::min(low,q);high=std::max(high,q);
        }
        return {low,high};
    }

    // 对已确认相交的两片三角形，沿两面法线和九条边叉积轴求最小分离平移量。
    // 它描述局部面片的相交深度。交线长度、胶囊间距和闭体穿深另计。
    double SeparationMm(const Triangle& other)const
    {
        double best=1.e30;
        const auto check=[&](Vec axis){
            const double d=glm::dot(axis,axis);
            if(d<1.e-30)return;
            axis/=std::sqrt(d);
            double amin=0,amax=0,bmin=1.e30,bmax=-1.e30;
            for(int j=0;j<3;++j)
            {
                const double a=glm::dot(axis,vertex[j]-vertex[0]);
                const double b=glm::dot(axis,other.vertex[j]-vertex[0]);
                amin=std::min(amin,a);amax=std::max(amax,a);
                bmin=std::min(bmin,b);bmax=std::max(bmax,b);
            }
            best=std::min({best,amax-bmin,bmax-amin});
        };
        check(normal);check(other.normal);
        for(int j=0;j<3;++j)for(int k=0;k<3;++k)
            check(glm::cross(vertex[(j+1)%3]-vertex[j],other.vertex[(k+1)%3]-other.vertex[k]));
        return 1000.*std::max(0.,best);
    }

    double Intersect(const Triangle& b)const
    {
        Vec left,right;
        if(!Cut(b,left) || !b.Cut(*this,right))return 0;
        const auto axis=glm::cross(normal,b.normal);
        if(glm::dot(axis,axis)<1.e-24)return 0;
        const auto n=glm::normalize(axis);
        const auto u=Section(left,n),v=b.Section(right,n);
        return std::min(u.y,v.y)-std::max(u.x,v.x);
    }
};

struct Tree
{
    struct Node
    {
        Vec lo,hi;
        unsigned begin,end,child;
    };
    std::vector<Face> faces;
    std::vector<Triangle> tri;
    std::vector<unsigned> ids;
    std::vector<Node> nodes;
    std::set<Pair> existing;

    void Split(unsigned index,unsigned begin,unsigned end)
    {
        auto& node=nodes[index];
        node.begin=begin;node.end=end;node.child=0;
        if(end-begin<=4)return;
        Vec lo(1.e30),hi(-1.e30);
        auto center=[&](unsigned id){return tri[id].lo+tri[id].hi;};
        for(auto i=begin;i<end;++i)
        {
            lo=glm::min(lo,center(ids[i]));hi=glm::max(hi,center(ids[i]));
        }
        const auto extent=hi-lo;
        int axis=extent.y>extent.x?1:0;
        if(extent.z>extent[axis])axis=2;
        const auto mid=begin+(end-begin)/2;
        std::nth_element(ids.begin()+begin,ids.begin()+mid,ids.begin()+end,[&](unsigned a,unsigned b){
            const auto x=center(a)[axis],y=center(b)[axis];
            return x==y?a<b:x<y;
        });
        const unsigned start=unsigned(nodes.size());
        node.child=start;nodes.resize(start+2);
        Split(start,begin,mid);Split(start+1,mid,end);
    }

    void Refit(const std::vector<Vec>& x)
    {
        tri.resize(faces.size());
        for(unsigned i=0;i<faces.size();++i)tri[i].Set(x,faces[i]);
        if(nodes.empty())
        {
            ids.resize(tri.size());std::iota(ids.begin(),ids.end(),0u);
            nodes.resize(1);Split(0,0,unsigned(ids.size()));
        }
        for(auto i=nodes.rbegin();i!=nodes.rend();++i)
        {
            if(const auto c=i->child)
            {
                i->lo=glm::min(nodes[c].lo,nodes[c+1].lo);
                i->hi=glm::max(nodes[c].hi,nodes[c+1].hi);
            }
            else
            {
                i->lo=Vec(1.e30);i->hi=Vec(-1.e30);
                for(auto j=i->begin;j<i->end;++j)
                {
                    i->lo=glm::min(i->lo,tri[ids[j]].lo);
                    i->hi=glm::max(i->hi,tri[ids[j]].hi);
                }
            }
        }
    }

    template<class A>static bool Separated(const A& a,const A& b)
    {
        return glm::any(glm::lessThanEqual(a.hi,b.lo)) || glm::any(glm::lessThanEqual(b.hi,a.lo));
    }

    template<class Emit>void Visit(unsigned i,unsigned j,const Emit& emit)const
    {
        const auto& a=nodes[i];const auto& b=nodes[j];
        if(i!=j && Separated(a,b))return;
        if(i==j && a.child)
        {
            Visit(a.child,a.child,emit);Visit(a.child+1,a.child+1,emit);
            Visit(a.child,a.child+1,emit);
        }
        else if(a.child && (!b.child || a.end-a.begin>=b.end-b.begin))
        {
            Visit(a.child,j,emit);Visit(a.child+1,j,emit);
        }
        else if(b.child)
        {
            Visit(i,b.child,emit);Visit(i,b.child+1,emit);
        }
        else for(auto s=a.begin;s<a.end;++s)for(auto t=i==j?s+1:b.begin;t<b.end;++t)
        {
            const auto x=ids[s],y=ids[t];
            if(Separated(tri[x],tri[y]))continue;
            bool shared=false;
            for(auto u:faces[x])for(auto v:faces[y])shared|=u==v;
            if(shared)continue;
            const double length=tri[x].Intersect(tri[y]);
            if(length>Epsilon)emit(Pair(std::min(x,y),std::max(x,y)),length*1000);
        }
    }
};

inline Json Read(const Path& file)
{
    Json result;std::ifstream(file)>>result;return result;
}

inline Json Audit(const Json& input,const Path& out)
{
    const Path capture=input.at("capture").get<std::string>(),imports=input.at("imports").get<std::string>();
    const auto trace=Read(capture/"cloth-source-physics.json");
    const bool micro=input.contains("microstepIndex");
    const auto index=input.value("microstepIndex",0u);
    Json layout=trace.at("layout");
    unsigned frames=trace.at("frames");
    if(!frames || layout.empty() || trace.at("recordFrames").size()!=frames)
        throw std::runtime_error("Expected a complete chronological capture");
    auto file=capture/"positions.f32";
    if(micro)
    {
        const auto stem="steps-"+std::to_string(index);
        const auto meta=Read(capture/(stem+".json"));
        const auto selected=layout.at(index);
        if(meta.at("name")!=selected.at("name") || meta.at("times").size()!=meta.at("frames").size()+1)
            throw std::runtime_error("Inconsistent microstep metadata");
        layout=Json::array({selected});
        frames=unsigned(meta.at("times").size());
        file=capture/(stem+".f32");
    }
    Json report=Json::object();
    std::ofstream rows(out/"intersections.csv");
    rows<<"piece,"<<(micro?"step":"frame")<<",faceA,faceB,intersection_mm,existed_at_rest\n";
    std::ifstream stream(file,std::ios::binary);
    std::size_t stride=0;
    for(const auto& item:layout)
        stride+=item.at("particles").get<unsigned>()+item.at("vertices").get<unsigned>();
    using F3=std::array<float,3>;
    if(std::filesystem::file_size(file)!=stride*frames*sizeof(F3))
        throw std::runtime_error("Inconsistent capture size");
    std::size_t start=0;
    for(const auto& item:layout)
    {
        Tree tree;
        const auto name=item.at("name").get<std::string>();
        const auto mesh=Read(imports/(name.substr(name.find_last_of('/')+2)+".json"));
        const auto& indices=mesh.at("indices");
        const auto count=item.at("vertices").get<unsigned>();
        if(!count || count!=mesh.at("vertices").size() || indices.empty() || indices.size()%3)
            throw std::runtime_error("Mismatched surface "+name);
        for(std::size_t i=0;i<indices.size();i+=3)
        {
            Face f={indices[i],indices[i+1],indices[i+2]};
            for(auto id:f)if(id>=count)throw std::runtime_error("Invalid face "+name);
            tree.faces.push_back(f);
        }
        std::vector<Vec> vertices(count);
        std::vector<F3> buffer(count);
        for(unsigned i=0;i<count;++i)
        {
            const auto& p=mesh.at("vertices")[i].at("position");
            vertices[i]=Vec(p[0].get<double>(),p[1].get<double>(),p[2].get<double>());
        }
        tree.Refit(vertices);
        tree.Visit(0,0,[&](Pair pair,double){tree.existing.insert(pair);});
        start+=item.at("particles").get<unsigned>();
        unsigned peak=0,affected=0,first=frames,worst=frames;
        double sum=0,maximum=0,depth=0,depthSum=0,knownDepth=0;
        unsigned longest=0,deepest=0,last=0;
        Pair deepestPair{},longestPair{};
        std::map<Pair,std::pair<unsigned,unsigned>> runs;
        std::vector<double> frameDepths(frames);
        for(unsigned i=0;i<frames;++i)
        {
            if(!micro && trace["recordFrames"][i]!=i)throw std::runtime_error("Non-consecutive frames");
            stream.seekg(std::streamoff((stride*i+start)*sizeof(F3)));
            if(!stream.read(reinterpret_cast<char*>(buffer.data()),count*sizeof(F3)))
                throw std::runtime_error("Incomplete surface data");
            for(unsigned j=0;j<count;++j)vertices[j]=Vec(buffer[j][0],buffer[j][1],buffer[j][2]);
            tree.Refit(vertices);
            unsigned pairs=0;
            double length=0;
            tree.Visit(0,0,[&](Pair pair,double mm){
                const bool known=tree.existing.count(pair)>0;
                rows<<name<<','<<i<<','<<pair.first<<','<<pair.second<<','<<mm<<','<<known<<'\n';
                const double gap=tree.tri[pair.first].SeparationMm(tree.tri[pair.second]);
                if(known){knownDepth=std::max(knownDepth,gap);return;}
                ++pairs;length+=mm;
                auto& run=runs[pair];
                run.second=run.first+1==i?run.second+1:1;
                run.first=i;
                if(run.second>longest){longest=run.second;last=i;longestPair=pair;}
                frameDepths[i]=std::max(frameDepths[i],gap);
                if(gap>depth){depth=gap;deepest=i;deepestPair=pair;}
            });
            if(pairs){++affected;first=std::min(i,first);peak=std::max(peak,pairs);}
            if(length>maximum){maximum=length;worst=i;}
            sum+=length;depthSum+=frameDepths[i];
        }
        std::sort(frameDepths.begin(),frameDepths.end());
        start+=count;
        report[name]={{"samples",frames},{"microsteps",micro},{"restPairs",tree.existing.size()},
            {"samplesWithNewIntersections",affected},{"peakNewPairs",peak},{"summedMmSamples",sum},
            {"firstSample",affected?Json(first):Json(nullptr)},{"maxLengthSample",affected?Json(worst):Json(nullptr)},
            {"maximumSumMm",maximum},{"peakPairDepthMm",depth},{"summedFrameDepthMm",depthSum},
            {"p99FrameDepthMm",frameDepths[std::size_t(.99*(frames-1))]},
            {"deepestSample",affected?Json(deepest):Json(nullptr)},{"deepestPair",affected?Json(deepestPair):Json(nullptr)},
            {"longestPairRun",longest},{"longestPair",affected?Json(longestPair):Json(nullptr)},
            {"longestRunEnd",affected?Json(last):Json(nullptr)},{"existingPairPeakDepthMm",knownDepth}};
        std::cout<<"CLOTH_INTERSECTIONS "<<name<<" frames="<<affected<<" peak="<<peak<<" mm="<<maximum<<std::endl;
    }
    if(!rows.flush() || report.size()!=layout.size())throw std::runtime_error("Invalid trace or audit output");
    return report;
}
}
