#include "VansPcgRoadJunction.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>

namespace Vans
{
namespace
{
using Roads = std::vector<const VansPcgEvaluatedSpline*>;
constexpr float GradeTolerance = .35f; // Maximum vertical separation at a ground-level crossing.
constexpr float CellSize = 12.f;
constexpr float MinCrossingSine = .05f;
constexpr float Pi = 3.14159265358979323846f;

glm::vec2 XZ(glm::vec3 p) { return {p.x,p.z}; }
float Cross(glm::vec2 a, glm::vec2 b) { return a.x*b.y-a.y*b.x; }
struct Segment { std::size_t road, row; };
struct Visit { std::size_t road; float distance; };
struct Contact
{
    glm::vec3 center;
    float low, high;
    std::vector<Visit> visits;
};

float Extension(const VansPcgSplineSample& p) { return std::max(p.leftWidth,p.rightWidth); }

void Intersect(const Roads& roads, Segment a, Segment b, float snap, std::vector<Contact>& contacts)
{
    const auto& sa=roads[a.road]->samples;
    const auto& sb=roads[b.road]->samples;
    if (a.road==b.road && (a.row==b.row || a.row+1==b.row || b.row+1==a.row)) return;
    const auto& p=sa[a.row]; const auto& q=sb[b.row];
    const auto& p1=sa[a.row+1]; const auto& q1=sb[b.row+1];
    const auto u=XZ(p1.position-p.position), v=XZ(q1.position-q.position);
    const float lu=glm::length(u), lv=glm::length(v), det=Cross(u,v);
    if (lu<.0001f || lv<.0001f || std::abs(det)<MinCrossingSine*lu*lv) return;
    const auto offset=XZ(q.position-p.position);
    const float ta=Cross(offset,v)/det, tb=Cross(offset,u)/det;
    const auto accessible=[](float t, float length, std::size_t row, std::size_t count, float reach)
    {
        constexpr float roundoff=1.e-4f;
        return t*length >= -(row==0?reach:roundoff) &&
               (t-1)*length <= (row+2==count?reach:roundoff);
    };
    const float sinAngle=std::abs(det)/(lu*lv);
    if (!accessible(ta,lu,a.row,sa.size(),Extension(q)/sinAngle) ||
        !accessible(tb,lv,b.row,sb.size(),Extension(p)/sinAngle)) return;
    // Two disjoint terminal extensions do not establish a junction.
    if ((ta<0 || ta>1) && (tb<0 || tb>1) &&
        glm::distance(XZ(glm::mix(p.position,p1.position,std::clamp(ta,0.f,1.f))),
                      XZ(glm::mix(q.position,q1.position,std::clamp(tb,0.f,1.f))))>snap) return;
    const float ha=glm::mix(p.position.y,p1.position.y,ta), hb=glm::mix(q.position.y,q1.position.y,tb);
    if (std::abs(ha-hb)>GradeTolerance) return;
    const Visit visits[]={{a.road,glm::mix(p.distance,p1.distance,std::clamp(ta,0.f,1.f))},
                          {b.road,glm::mix(q.distance,q1.distance,std::clamp(tb,0.f,1.f))}};
    if (a.road==b.road && std::abs(visits[0].distance-visits[1].distance)<=snap) return;
    const glm::vec2 pos=XZ(p.position)+ta*u;
    auto found=std::find_if(contacts.begin(),contacts.end(),[&](const Contact& c){
        return glm::distance(XZ(c.center),pos)<=snap && std::max({ha,hb,c.high})-std::min({ha,hb,c.low})<=GradeTolerance;
    });
    if (found==contacts.end())
    {
        contacts.push_back({{pos.x,(ha+hb)*.5f,pos.y},std::min(ha,hb),std::max(ha,hb),{}});
        found=std::prev(contacts.end());
    }
    found->low=std::min({found->low,ha,hb}); found->high=std::max({found->high,ha,hb});
    for (const auto visit:visits)
        if (std::none_of(found->visits.begin(),found->visits.end(),[&](Visit old){
            return old.road==visit.road && std::abs(old.distance-visit.distance)<=snap;
        })) found->visits.push_back(visit);
}

struct Arm
{
    std::size_t visit, row;
    int direction;
    glm::vec2 outward;
    float reach;
    glm::vec3 cw{}, ccw{};
    std::vector<std::pair<std::size_t,int>> coincident;
};

std::size_t RowAt(const VansPcgEvaluatedSpline& r,float station)
{
    const auto it=std::lower_bound(r.samples.begin(),r.samples.end(),station,
        [](const VansPcgSplineSample& p,float s){return p.distance<s;});
    return std::min<std::size_t>(it-r.samples.begin(),r.samples.size()-1);
}

// A curved approach can put the centerline intersection outside the polygon's
// visibility kernel. In this case choose a fan origin visible from every edge.
bool FitFanOrigin(const Roads& roads,VansPcgRoadJunction& patch)
{
    const auto origin=XZ(patch.center);
    const auto& rim=patch.boundary;
    const auto facesAllEdges=[&](glm::vec2 point) {
        for (std::size_t i=0;i<rim.size();++i)
            if (Cross(XZ(rim[i])-point,XZ(rim[(i+1)%rim.size()])-point)<=1.e-6f) return false;
        return true;
    };
    if (facesAllEdges(origin)) return true;
    const auto lo=patch.minimum-origin,hi=patch.maximum-origin;
    std::vector<glm::vec2> kernel={lo,{hi.x,lo.y},hi,{lo.x,hi.y}};
    for (std::size_t i=0;i<rim.size();++i)
    {
        const auto a=XZ(rim[i])-origin,edge=XZ(rim[(i+1)%rim.size()])-origin-a;
        std::vector<glm::vec2> clipped;
        for (std::size_t j=0;j<kernel.size();++j)
        {
            const auto p=kernel[j],q=kernel[(j+1)%kernel.size()];
            const float dp=Cross(edge,p-a),dq=Cross(edge,q-a);
            if (dp>=0) clipped.push_back(p);
            if ((dp<0)!=(dq<0)) clipped.push_back(glm::mix(p,q,dp/(dp-dq)));
        }
        if (clipped.size()<3) return false;
        kernel=std::move(clipped);
    }
    glm::vec2 middle(0);
    for (const auto p:kernel) middle+=p;
    middle=origin+middle/float(kernel.size());
    if (!facesAllEdges(middle)) return false;

    // Sample the nearest participating approach for the displaced origin's
    // grade and crossfall, including the two separate intervals of a self-crossing.
    float closest=std::numeric_limits<float>::max();
    for (const auto cut:patch.cuts)
    {
        const auto& rows=roads[cut.road]->samples;
        for (auto i=cut.first;i<cut.last;++i)
        {
            const auto& a=rows[i];const auto& b=rows[i+1];
            const auto segment=XZ(b.position-a.position);
            const float length2=glm::dot(segment,segment);
            if (length2<1.e-8f) continue;
            const float t=std::clamp(glm::dot(middle-XZ(a.position),segment)/length2,0.f,1.f);
            const auto at=glm::mix(a.position,b.position,t);
            const auto delta=middle-XZ(at);
            const float distance2=glm::dot(delta,delta);
            if (distance2>=closest) continue;
            const float lateral=Cross(segment,delta)/std::sqrt(length2);
            const float bank=glm::mix(a.bankAngleDegrees,b.bankAngleDegrees,t);
            patch.center={middle.x,at.y+lateral*std::tan(glm::radians(bank)),middle.y};
            closest=distance2;
        }
    }
    return closest<std::numeric_limits<float>::max();
}

bool MakePatch(const Roads& roads,const Contact& c,const std::vector<std::vector<float>>& stations,
    float snap,float tolerance,VansPcgRoadJunction& patch)
{
    std::vector<Arm> arms;
    float narrow=std::numeric_limits<float>::max();
    patch.center=c.center;
    for (std::size_t i=0;i<c.visits.size();++i)
    {
        const auto visit=c.visits[i];
        const auto& r=*roads[visit.road];
        const auto at=RowAt(r,visit.distance);
        const auto& p=r.samples[at];
        narrow=std::min({narrow,p.leftWidth,p.rightWidth});
        patch.cuts.push_back({visit.road,0,r.samples.size()-1});
        for (int sign:{-1,1})
        {
            const float available=sign>0?r.length-visit.distance:visit.distance;
            if (available<=snap) continue;
            // A short terminal stub wholly inside another road has no outlet.
            const auto tip=sign>0?r.samples.back().position:r.samples.front().position;
            if (available<2*Extension(p) && std::any_of(c.visits.begin(),c.visits.end(),[&](const Visit& other){
                if (other.road==visit.road && std::abs(other.distance-visit.distance)<=snap) return false;
                const auto& host=*roads[other.road];
                const auto& row=host.samples[RowAt(host,other.distance)];
                if (std::abs(glm::dot(glm::normalize(XZ(p.tangent)),glm::normalize(XZ(row.tangent))))>=.98f)
                    return false;
                // Test the actual host ribbon near this visit. A tangent line
                // at a curved intersection can put a contained tip outside it.
                const float span=available+2*Extension(row);
                const auto first=RowAt(host,other.distance-span);
                const auto last=RowAt(host,other.distance+span);
                for (auto j=first?first-1:0;j<last;++j)
                {
                    const auto& a=host.samples[j];const auto& b=host.samples[j+1];
                    const auto segment=XZ(b.position-a.position),offset=XZ(tip-a.position);
                    const float length2=glm::dot(segment,segment);
                    if (length2<1.e-8f) continue;
                    const float t=glm::dot(segment,offset)/length2;
                    if (t<0 || t>1) continue;
                    const float side=Cross(segment,offset)/std::sqrt(length2);
                    if (side>=-glm::mix(a.leftWidth,b.leftWidth,t) && side<=glm::mix(a.rightWidth,b.rightWidth,t) &&
                        std::abs(tip.y-glm::mix(a.position.y,b.position.y,t))<=GradeTolerance) return true;
                }
                return false;
            })) continue;
            const auto probe=RowAt(r,visit.distance+sign*std::min(available,std::max(1.f,Extension(p))));
            auto direction=XZ(r.samples[probe].position-c.center);
            if (glm::length(direction)<snap) direction=float(sign)*XZ(p.tangent);
            arms.push_back({i,at,sign,glm::normalize(direction),0});
        }
    }
    if (arms.size()<3) return false;
    // Parallel centerlines can share an outlet (e.g. a narrow overlay authored
    // along a wider street). Trim both sources and use the containing cross section once.
    const auto widths=[&](const Arm& a) {
        const auto& p=roads[c.visits[a.visit].road]->samples[a.row];
        return a.direction>0?glm::vec2(p.leftWidth,p.rightWidth):glm::vec2(p.rightWidth,p.leftWidth);
    };
    std::stable_sort(arms.begin(),arms.end(),[&](const Arm& a,const Arm& b){
        const auto u=widths(a),v=widths(b);return u.x+u.y>v.x+v.y;
    });
    std::vector<Arm> outlets;
    for (const auto& a:arms)
    {
        auto shared=std::find_if(outlets.begin(),outlets.end(),[&](const Arm& other){
            return glm::dot(a.outward,other.outward)>.9998f &&
                glm::all(glm::lessThanEqual(widths(a),widths(other)+snap));
        });
        if (shared==outlets.end()) outlets.push_back(a);
        else shared->coincident.emplace_back(a.visit,a.direction);
    }
    arms=std::move(outlets);
    if (arms.size()<3) return false;
    std::sort(arms.begin(),arms.end(),[](const Arm& a,const Arm& b){
        return std::atan2(a.outward.y,a.outward.x)<std::atan2(b.outward.y,b.outward.x);
    });
    const float radius=std::clamp(narrow,.25f,6.f);
    for (std::size_t i=0;i<arms.size();++i)
    {
        auto& a=arms[i]; auto& b=arms[(i+1)%arms.size()];
        float angle=std::atan2(Cross(a.outward,b.outward),glm::dot(a.outward,b.outward));
        if (angle<0) angle+=2*Pi;
        if (angle<.10f) return false;
        if (angle<Pi-.05f)
        {
            const float wa=widths(a).y,wb=widths(b).x;
            const float trim=radius/std::tan(angle*.5f);
            a.reach=std::max(a.reach,(wb+wa*std::cos(angle))/std::sin(angle)+trim);
            b.reach=std::max(b.reach,(wa+wb*std::cos(angle))/std::sin(angle)+trim);
        }
    }
    for (auto& a:arms)
    {
        const auto v=c.visits[a.visit];
        const auto& r=*roads[v.road];
        const auto trim=[&](std::size_t visit,int sign) {
            const auto at=c.visits[visit];
            const auto& road=*roads[at.road];
            float limit=sign>0?road.length:0.f;
            for (float next:stations[at.road])
                if (sign*(next-at.distance)>snap && sign*(next-at.distance)<2*sign*(limit-at.distance))
                    limit=(at.distance+next)*.5f;
            const float desired=at.distance+sign*std::max(a.reach,snap);
            auto row=RowAt(road,desired);
            if (sign<0 && row && road.samples[row].distance>desired) --row;
            const auto split=RowAt(road,limit);
            row=sign>0?std::min(row,split):std::max(row,split);
            if (sign>0) patch.cuts[visit].last=row;else patch.cuts[visit].first=row;
            return row;
        };
        a.row=trim(a.visit,a.direction);
        for (auto [visit,sign]:a.coincident) trim(visit,sign);
        const auto& p=r.samples[a.row];
        a.cw=PcgRoadSide(p,a.direction<0);
        a.ccw=PcgRoadSide(p,a.direction>0);
        a.outward=float(a.direction)*glm::normalize(XZ(p.tangent));
    }
    for (std::size_t i=0;i<arms.size();++i)
    {
        const auto& a=arms[i]; const auto& b=arms[(i+1)%arms.size()];
        patch.entrances.push_back({c.visits[a.visit].road,a.row,patch.boundary.size(),a.direction>0});
        const auto append=[&](glm::vec3 position,float weight) {
            patch.boundary.push_back(position);
            patch.boundaryWeights.push_back(weight);
        };
        append(a.cw,0); append(a.ccw,0);
        const float det=Cross(a.outward,b.outward);
        if (det<.025f) continue; // straight or outside corner
        const auto start=XZ(a.ccw),end=XZ(b.cw);
        const float legA=-Cross(end-start,b.outward)/det;
        const float legB=Cross(a.outward,end-start)/det;
        if (legA<=.001f || legB<=.001f) continue;
        const float half=.5f*std::atan2(det,glm::dot(a.outward,b.outward));
        const float trim=std::min({radius/std::tan(half),legA,legB});
        const float r=trim*std::tan(half);
        const auto corner=start-legA*a.outward;
        const auto center=corner+glm::normalize(a.outward+b.outward)*(r/std::sin(half));
        const auto radial=corner+trim*a.outward-center;
        const float sweep=Pi-2*half;
        const float maxAngle=2*std::acos(std::clamp(1-tolerance/std::max(r,.001f),-1.f,.999999f));
        const int steps=std::clamp(int(std::ceil(sweep/maxAngle)),2,96);
        const float total=legA+legB-2*trim+sweep*r;
        for (int j=0;j<=steps;++j)
        {
            const float angle=-sweep*j/steps;
            const auto pos=center+glm::vec2(radial.x*std::cos(angle)-radial.y*std::sin(angle),
                                            radial.x*std::sin(angle)+radial.y*std::cos(angle));
            const float weight=(legA-trim-angle*r)/total;
            const float h=glm::mix(a.ccw.y,b.cw.y,weight);
            if (glm::distance(pos,start)>.0005f && glm::distance(pos,end)>.0005f)
                append({pos.x,h,pos.y},weight);
        }
    }
    patch.minimum=patch.maximum=XZ(patch.center);
    for (const auto vertex:patch.boundary)
    {
        const auto p=XZ(vertex);
        patch.minimum=glm::min(patch.minimum,p);patch.maximum=glm::max(patch.maximum,p);
    }
    return FitFanOrigin(roads,patch);
}
}

std::vector<VansPcgRoadJunction> BuildPcgRoadJunctions(const Roads& roads,float tolerance,std::vector<std::string>* warnings)
{
    const float snap=std::clamp(tolerance*2,.02f,.15f);
    std::map<std::pair<int,int>,std::vector<Segment>> cells;
    std::vector<Contact> contacts;
    // Stable traversal independent of terrain priority and asset array order.
    std::vector<std::size_t> order;
    float maxWidth=0;
    for (std::size_t i=0;i<roads.size();++i) if (roads[i])
    {
        order.push_back(i);
        for (const auto& p:roads[i]->samples) maxWidth=std::max(maxWidth,Extension(p));
    }
    std::sort(order.begin(),order.end(),[&](auto a,auto b){return roads[a]->id<roads[b]->id;});
    for (auto i:order)
    {
        const auto& rows=roads[i]->samples;
        for (std::size_t j=0;j+1<rows.size();++j)
        {
            auto p=XZ(rows[j].position),q=XZ(rows[j+1].position);
            const auto delta=q-p;
            if (glm::dot(delta,delta)<1.e-8f) continue;
            const auto dir=glm::normalize(delta);
            // Match the maximum oblique endpoint reach used by Intersect.
            if (!j) p-=dir*(maxWidth/MinCrossingSine);
            if (j+2==rows.size()) q+=dir*(maxWidth/MinCrossingSine);
            const auto lo=glm::ivec2(glm::floor((glm::min(p,q)-snap)/CellSize));
            const auto hi=glm::ivec2(glm::floor((glm::max(p,q)+snap)/CellSize));
            std::set<std::pair<std::size_t,std::size_t>> visited;
            for (int x=lo.x;x<=hi.x;++x) for (int z=lo.y;z<=hi.y;++z)
            {
                auto& list=cells[{x,z}];
                for (auto other:list)
                    if (visited.emplace(other.road,other.row).second)
                        Intersect(roads,{i,j},other,snap,contacts);
                list.push_back({i,j});
            }
        }
    }
    std::vector<VansPcgRoadJunction> result;
    std::vector<std::vector<VansPcgRoadCut>> accepted(roads.size());
    std::vector<std::vector<float>> stations(roads.size());
    for (const auto& c:contacts) for (const auto v:c.visits) stations[v.road].push_back(v.distance);
    for (const auto& c:contacts)
    {
        const auto warn=[&](const char* reason) {
            if (warnings)
                warnings->push_back("Road junction at XZ ("+std::to_string(c.center.x)+", "+
                    std::to_string(c.center.z)+") retained its strips: "+reason);
        };
        VansPcgRoadJunction patch;
        if (!MakePatch(roads,c,stations,snap,tolerance,patch))
        {
            std::size_t arms=0;
            for (auto v:c.visits)
                arms+=(v.distance>snap)+(roads[v.road]->length-v.distance>snap);
            if (arms>=3) warn("insufficient separation or folded entrance sections");
            continue;
        }
        bool overlap=false;
        for (std::size_t i=0;i<patch.cuts.size();++i)
        {
            const auto cut=patch.cuts[i];
            const auto intersects=[&](const VansPcgRoadCut& other){
                return other.road==cut.road && cut.first<other.last && other.first<cut.last;
            };
            overlap|=cut.first>=cut.last || std::any_of(accepted[cut.road].begin(),accepted[cut.road].end(),intersects) ||
                std::any_of(patch.cuts.begin(),patch.cuts.begin()+i,intersects);
        }
        if (overlap) {warn("entrance intervals overlap");continue;}
        for (auto cut:patch.cuts) accepted[cut.road].push_back(cut);
        result.push_back(std::move(patch));
    }
    return result;
}

bool VansPcgRoadJunction::HeightAt(glm::vec2 world,float& height) const
{
    if (glm::any(glm::lessThan(world,minimum)) || glm::any(glm::greaterThan(world,maximum))) return false;
    const auto offset=world-XZ(center);
    for (std::size_t i=0;i<boundary.size();++i)
    {
        const auto a=boundary[i]-center,b=boundary[(i+1)%boundary.size()]-center;
        const float area=Cross(XZ(a),XZ(b));
        const float u=Cross(offset,XZ(b))/area,v=Cross(XZ(a),offset)/area;
        if (std::min(u,v)>=-1.e-5f && u+v<=1.00001f)
        { height=center.y+u*a.y+v*b.y; return true; }
    }
    return false;
}
}
