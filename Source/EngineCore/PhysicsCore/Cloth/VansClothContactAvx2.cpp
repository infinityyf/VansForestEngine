#include "VansClothContactAvx2.h"
#include <immintrin.h>
#include <cfloat>
#include <cmath>

namespace VansEngine::Cloth::Batch
{
namespace
{
// 3×3 应变块沿用与标量路径相同的双精度消元次序。
using D=__m256d;
inline D Add(D a,D b){return _mm256_add_pd(a,b);}
inline D Sub(D a,D b){return _mm256_sub_pd(a,b);}
inline D Mul(D a,D b){return _mm256_mul_pd(a,b);}
struct Four
{
    D v;
    Four(double x):v(_mm256_set1_pd(x)){}
    Four(D x):v(x){}
    Four(__m128 x):v(_mm256_cvtps_pd(x)){}
    Four operator+(Four a)const{return Add(v,a.v);}
    Four operator-(Four a)const{return Sub(v,a.v);}
    Four operator*(Four a)const{return Mul(v,a.v);}
    Four operator/(Four a)const{return _mm256_div_pd(v,a.v);}
    bool operator>(double a)const{return _mm256_movemask_pd(_mm256_cmp_pd(v,_mm256_set1_pd(a),_CMP_GT_OQ))==15;}
};
using F=__m128;
struct Column3 {F x,y,z;};
inline Column3 operator+(Column3 a,Column3 b){return {_mm_add_ps(a.x,b.x),_mm_add_ps(a.y,b.y),_mm_add_ps(a.z,b.z)};}
inline Column3 operator-(Column3 a,Column3 b){return {_mm_sub_ps(a.x,b.x),_mm_sub_ps(a.y,b.y),_mm_sub_ps(a.z,b.z)};}
inline Column3 operator*(Column3 a,F b){return {_mm_mul_ps(a.x,b),_mm_mul_ps(a.y,b),_mm_mul_ps(a.z,b)};}
inline F Dot(Column3 a,Column3 b)
{
    return _mm_add_ps(_mm_add_ps(_mm_mul_ps(a.x,b.x),_mm_mul_ps(a.y,b.y)),_mm_mul_ps(a.z,b.z));
}
inline Column3 GatherPoints(const Points& x,__m128i p)
{
    return {_mm_i32gather_ps(x.x.data(),p,4),_mm_i32gather_ps(x.y.data(),p,4),_mm_i32gather_ps(x.z.data(),p,4)};
}
inline void Unpack(Column3 v,glm::vec3* result)
{
    alignas(16) float a[4],b[4],c[4];
    _mm_store_ps(a,v.x);_mm_store_ps(b,v.y);_mm_store_ps(c,v.z);
    for(int j=0;j<4;++j)result[j]={a[j],b[j],c[j]};
}
}

// 每批连续四面来自同一着色集合，允许共享只读挂点，不允许共享可写点。
bool Strains(const VansClothTopology::Strain* s,Index groups,const float* w,Points& x,
    float normal,float shear,glm::vec3* lambda)
{
    const auto k=_mm_set1_ps(.7071067811865475f);
    for(;groups;--groups,s+=4,lambda+=4)
    {
        const auto column=[&](float VansClothTopology::Strain::* field){
            return _mm_setr_ps(s[0].*field,s[1].*field,s[2].*field,s[3].*field);};
        const auto invU=column(&VansClothTopology::Strain::invU),invV=column(&VansClothTopology::Strain::invV);
        const auto skew=column(&VansClothTopology::Strain::skew),area=column(&VansClothTopology::Strain::area);
        const F zero=_mm_setzero_ps();
        const F gx[]={_mm_sub_ps(zero,invU),invU,zero};
        const F gy[]={_mm_sub_ps(_mm_sub_ps(zero,skew),invV),skew,invV};
        F mass[3];
        Column3 point[3];
        Four xx(0.),xy(0.),yy(0.);
        for(int i=0;i<3;++i)
        {
            const auto index=_mm_setr_epi32(s[0].points[i],s[1].points[i],s[2].points[i],s[3].points[i]);
            point[i]=GatherPoints(x,index);
            mass[i]=_mm_i32gather_ps(w,index,4);
            const Four m(mass[i]),a(gx[i]),b(gy[i]);
            xx=xx+m*a*a;xy=xy+m*a*b;yy=yy+m*b*b;
        }
        const auto ab=point[1]-point[0],ac=point[2]-point[0];
        const auto u=ab*invU,v=ab*skew+ac*invV;
        const auto load=[&](int i){return _mm_setr_ps(lambda[0][i],lambda[1][i],lambda[2][i],lambda[3][i]);};
        Four a(load(0)),b(load(1)),c(load(2));
        if(!StrainIncrement(Four(Dot(u,u)),Four(Dot(u,v)),Four(Dot(v,v)),xx,xy,yy,
            Four(_mm_div_ps(_mm_set1_ps(normal),area)),Four(_mm_div_ps(_mm_set1_ps(shear),area)),a,b,c,true,true))
            return false;
        const Column3 dl{_mm256_cvtpd_ps(a.v),_mm256_cvtpd_ps(b.v),_mm256_cvtpd_ps(c.v)};
        const auto exponent=_mm_set1_epi32(0x7f800000);
        const auto finite=[&](F value){
            return _mm_cmpgt_epi32(exponent,_mm_and_si128(_mm_castps_si128(value),exponent));};
        if(_mm_movemask_epi8(_mm_and_si128(finite(dl.x),_mm_and_si128(finite(dl.y),finite(dl.z))))!=65535)return false;
        glm::vec3 change[4];Unpack(dl,change);
        for(int j=0;j<4;++j)lambda[j]+=change[j];
        const auto mix=_mm_mul_ps(k,dl.z);
        const auto p=u*dl.x+v*mix,q=v*dl.y+u*mix;
        for(int i=0;i<3;++i)
        {
            Unpack((p*gx[i]+q*gy[i])*mass[i],change);
            for(int j=0;j<4;++j)
            {
                const auto id=s[j].points[i];
                if(w[id]>0)x.Add(id,change[j]);
            }
        }
    }
    return true;
}

namespace
{
using Wide=__m256;
struct Wide3 {Wide x,y,z;};
inline Wide3 operator+(Wide3 a,Wide3 b){return {_mm256_add_ps(a.x,b.x),_mm256_add_ps(a.y,b.y),_mm256_add_ps(a.z,b.z)};}
inline Wide3 operator-(Wide3 a,Wide3 b){return {_mm256_sub_ps(a.x,b.x),_mm256_sub_ps(a.y,b.y),_mm256_sub_ps(a.z,b.z)};}
inline Wide3 operator*(Wide3 a,Wide b){return {_mm256_mul_ps(a.x,b),_mm256_mul_ps(a.y,b),_mm256_mul_ps(a.z,b)};}
inline Wide3 Cross(Wide3 a,Wide3 b){
        return Wide3{_mm256_sub_ps(_mm256_mul_ps(a.y,b.z),_mm256_mul_ps(a.z,b.y)),
            _mm256_sub_ps(_mm256_mul_ps(a.z,b.x),_mm256_mul_ps(a.x,b.z)),
            _mm256_sub_ps(_mm256_mul_ps(a.x,b.y),_mm256_mul_ps(a.y,b.x))};}
inline Wide Dot(Wide3 a,Wide3 b)
{
    return _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(a.x,b.x),_mm256_mul_ps(a.y,b.y)),_mm256_mul_ps(a.z,b.z));
}
inline Wide3 GatherPoints(const Points& x,__m256i p)
{
    return {_mm256_i32gather_ps(x.x.data(),p,4),_mm256_i32gather_ps(x.y.data(),p,4),_mm256_i32gather_ps(x.z.data(),p,4)};
}
inline void Unpack(Wide3 v,glm::vec3* result)
{
    alignas(32) float a[8],b[8],c[8];
    _mm256_store_ps(a,v.x);_mm256_store_ps(b,v.y);_mm256_store_ps(c,v.z);
    for(int j=0;j<8;++j)result[j]={a[j],b[j],c[j]};
}
}

// 八个面的气动力独立计算。按标量面的原先顺序累加，允许共享顶点。
void Aerodynamics(const VansClothTopology::Strain* s,Index groups,const Points& x,
    const glm::vec3* velocity,const glm::vec3* corners,glm::vec3 minimum,glm::vec3 extent,
    const float* scale,float exposure,float drag,float lift,glm::vec3* force,float* slopes)
{
    const auto fill=[](float a){return _mm256_set1_ps(a);};
    const auto pack=[&](glm::vec3 a){return Wide3{fill(a.x),fill(a.y),fill(a.z)};};
    const auto div=[](Wide3 a,Wide b){return Wide3{_mm256_div_ps(a.x,b),_mm256_div_ps(a.y,b),_mm256_div_ps(a.z,b)};};
    const auto blend=[&](Wide3 a,Wide3 b,Wide w){return a*_mm256_sub_ps(fill(1),w)+b*w;};
    const auto unit=[&](Wide a,float f){return _mm256_min_ps(fill(1),_mm256_max_ps(fill(0),_mm256_mul_ps(a,fill(f))));};
    // GLM 的 vec3 / 标量为先取倒数再乘，vec3 /= 标量为逐分量除法。
    for(;groups;--groups,s+=8)
    {
        Wide3 p[3],v[3];
        for(int i=0;i<3;++i)
        {
            const auto idx=_mm256_setr_epi32(s[0].points[i],s[1].points[i],s[2].points[i],s[3].points[i],
                s[4].points[i],s[5].points[i],s[6].points[i],s[7].points[i]);
            p[i]=GatherPoints(x,idx);
            const auto offset=_mm256_mullo_epi32(idx,_mm256_set1_epi32(sizeof(glm::vec3)/sizeof(float)));
            v[i]={_mm256_i32gather_ps(&velocity->x,offset,4),_mm256_i32gather_ps(&velocity->y,offset,4),
                _mm256_i32gather_ps(&velocity->z,offset,4)};
        }
        const auto n=Cross(p[1]-p[0],p[2]-p[0]);
        const auto area=_mm256_sqrt_ps(Dot(n,n));
        const auto q=(p[0]+p[1]+p[2])*fill(1.f/3.f)-pack(minimum);
        const auto a=unit(q.x,extent.x),b=unit(q.y,extent.y),c=unit(q.z,extent.z);
        const auto side=[&](int i){return blend(pack(corners[i]),pack(corners[i+1]),a);};
        const auto air=blend(blend(side(0),side(2),b),blend(side(4),side(6),b),c);
        const auto relative=air-(v[0]+v[1]+v[2])*fill(1.f/3.f);
        const auto speed=_mm256_sqrt_ps(Dot(relative,relative));
        const auto valid=_mm256_and_ps(_mm256_cmp_ps(area,fill(1.e-12f),_CMP_GT_OQ),_mm256_cmp_ps(speed,fill(1.e-6f),_CMP_GT_OQ));
        const auto normal=div(n,_mm256_blendv_ps(fill(1),area,valid));
        const auto direction=relative*_mm256_div_ps(fill(1),_mm256_blendv_ps(fill(1),speed,valid));
        const auto cosine=Dot(normal,direction),mag=_mm256_andnot_ps(fill(-0.f),cosine);
        const auto scales=scale?_mm256_i32gather_ps(scale,_mm256_setr_epi32(s[0].face,s[1].face,s[2].face,s[3].face,
            s[4].face,s[5].face,s[6].face,s[7].face),4):fill(1);
        const auto density=_mm256_mul_ps(_mm256_mul_ps(_mm256_mul_ps(fill(.25f*1.225f),area),scales),fill(exposure));
        const auto mass=_mm256_mul_ps(_mm256_and_ps(valid,density),speed);
        const auto load=(direction*_mm256_mul_ps(fill(drag),mag)+(normal-direction*cosine)*_mm256_mul_ps(fill(lift),cosine))*_mm256_mul_ps(mass,speed);
        const auto slope=_mm256_mul_ps(mass,_mm256_add_ps(_mm256_mul_ps(fill(2*drag),mag),fill(lift)));
        glm::vec3 delta[8];Unpack(load*fill(1.f/3.f),delta);
        alignas(32) float gains[8];_mm256_store_ps(gains,_mm256_div_ps(slope,fill(3)));
        for(int k=0;k<8;++k)for(auto j:s[k].points){force[j]+=delta[k];slopes[j]+=gains[k];}
    }
}

// 铰链按图着色后的写入组推进。绕轴角保留标量 atan2，规避近折返时的象限和近似差异。
bool Bends(const VansClothTopology::Bend* h,Index groups,const float* w,Points& x,float compliance,
    float* lambda,const Points* previous,float damping)
{
    const auto negative=[](Wide a){return _mm256_xor_ps(a,_mm256_set1_ps(-0.f));};
    const auto negate=[&](Wide3 a){return Wide3{negative(a.x),negative(a.y),negative(a.z)};};
    const auto positive=[](Wide v){return _mm256_movemask_ps(_mm256_cmp_ps(v,_mm256_setzero_ps(),_CMP_GT_OQ))==255;};
    const float rate=previous?damping:0;
    for(;groups;--groups,h+=8,lambda+=8)
    {
        Wide3 point[4],g[4];
        __m256i ids[4];Wide weight[4];
        for(int i=0;i<4;++i)
        {
            ids[i]=_mm256_setr_epi32(h[0].points[i],h[1].points[i],h[2].points[i],h[3].points[i],
                h[4].points[i],h[5].points[i],h[6].points[i],h[7].points[i]);
            point[i]=GatherPoints(x,ids[i]);
            weight[i]=_mm256_i32gather_ps(w,ids[i],4);
        }
        const auto ab=point[1]-point[0],ac=point[2]-point[0],ad=point[3]-point[0];
        const auto n=Cross(ab,ac),m=Cross(ad,ab);
        const auto u=Dot(n,n),v=Dot(m,m),l2=Dot(ab,ab);
        if(!positive(l2)||!positive(u)||!positive(v))return false;
        const auto length=_mm256_sqrt_ps(l2);
        alignas(32) float sine[8],cosine[8],angle[8];
        _mm256_store_ps(sine,_mm256_div_ps(Dot(ab,Cross(n,m)),length));
        _mm256_store_ps(cosine,Dot(n,m));
        for(int i=0;i<8;++i)
        {
            constexpr float pi=3.14159265358979323846f;
            float d=std::atan2(sine[i],cosine[i])-h[i].restAngle;
            if(d>pi)d-=2*pi;
            if(d<-pi)d+=2*pi;
            angle[i]=d;
        }
        g[2]=n*_mm256_div_ps(negative(length),u);
        g[3]=m*_mm256_div_ps(negative(length),v);
        const auto sum=negate(g[2]*Dot(ac,ab)+g[3]*Dot(ad,ab));
        // GLM 的 vec3 / float 先求倒数再相乘，直接分量除法会改变舍入。
        g[1]=sum*_mm256_div_ps(_mm256_set1_ps(1.f),l2);
        g[0]=negate(g[1])-g[2]-g[3];
        const auto alpha=_mm256_div_ps(_mm256_set1_ps(compliance),_mm256_setr_ps(h[0].scale,h[1].scale,h[2].scale,h[3].scale,
            h[4].scale,h[5].scale,h[6].scale,h[7].scale));
        Wide mass=_mm256_setzero_ps(),travel=_mm256_setzero_ps();
        for(int i=0;i<4;++i)
        {
            mass=_mm256_add_ps(mass,_mm256_mul_ps(weight[i],Dot(g[i],g[i])));
            if(rate>0)travel=_mm256_add_ps(travel,Dot(g[i],point[i]-GatherPoints(*previous,ids[i])));
        }
        const auto denom=_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(1+rate),mass),alpha);
        if(!positive(denom) || _mm256_movemask_ps(_mm256_cmp_ps(denom,_mm256_set1_ps(FLT_MAX),_CMP_LE_OQ))!=255)return false;
        const auto old=_mm256_loadu_ps(lambda);
        const auto dl=_mm256_div_ps(_mm256_sub_ps(_mm256_sub_ps(negative(_mm256_load_ps(angle)),_mm256_mul_ps(alpha,old)),
            _mm256_mul_ps(_mm256_set1_ps(rate),travel)),denom);
        if(_mm256_movemask_ps(_mm256_cmp_ps(_mm256_andnot_ps(_mm256_set1_ps(-0.f),dl),_mm256_set1_ps(FLT_MAX),_CMP_LE_OQ))!=255)return false;
        _mm256_storeu_ps(lambda,_mm256_add_ps(old,dl));
        for(int i=0;i<4;++i)
        {
            glm::vec3 change[8];Unpack(g[i]*_mm256_mul_ps(weight[i],dl),change);
            for(int j=0;j<8;++j)
            {
                const auto id=h[j].points[i];
                if(w[id]>0)x.Add(id,change[j]);
            }
        }
    }
    return true;
}
}
