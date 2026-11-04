#include "VansRasterBounds.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <emmintrin.h>

namespace VansGraphics
{
    std::optional<VansRasterSkinningBounds> VansRasterSkinningBounds::Build(
        const std::vector<glm::mat4>& transforms, double minimumWeightSum, double maximumWeightSum)
    {
        if (transforms.empty() || !std::isfinite(minimumWeightSum) || !std::isfinite(maximumWeightSum) ||
            minimumWeightSum < 1024.0*std::numeric_limits<float>::min() || maximumWeightSum < minimumWeightSum ||
            maximumWeightSum > double(std::numeric_limits<float>::max())/128.0) return std::nullopt;
        VansRasterSkinningBounds result;
        double minimumScale=std::numeric_limits<double>::infinity(),maximumScale=0.0;
        for(const auto& matrix:transforms)
        {
            const double scale=matrix[3][3];
            if(matrix[0][3]!=0.0f || matrix[1][3]!=0.0f || matrix[2][3]!=0.0f || !std::isfinite(scale) || scale<=0.0)
                return std::nullopt;
            minimumScale=std::min(minimumScale,scale);maximumScale=std::max(maximumScale,scale);
        }
        // 导入后的仿射矩阵可能具有 1 ULP 的齐次尺度误差。每项按正 w
        // 归一化后仍为凸组合，权重同时乘原 w；不改写生产矩阵或权重。
        const double scaleGuard=32.0*std::numeric_limits<float>::epsilon();
        result.m_MinimumWeightSum=minimumWeightSum*minimumScale*(1.0-scaleGuard);
        result.m_MaximumWeightSum=maximumWeightSum*maximumScale*(1.0+scaleGuard);
        if(result.m_MinimumWeightSum<1024.0*std::numeric_limits<float>::min() ||
            result.m_MaximumWeightSum>double(std::numeric_limits<float>::max())/128.0) return std::nullopt;
        for (int column=0;column<4;++column) for (int row=0;row<4;++row)
        {
            result.m_MinimumDelta[column][row]=std::numeric_limits<double>::infinity();
            result.m_MaximumDelta[column][row]=-std::numeric_limits<double>::infinity();
            result.m_MaximumAbsolute[column][row]=0.0;
        }
        for (const auto& matrix:transforms)
        {
            for (int column=0;column<4;++column) for (int row=0;row<4;++row)
            {
                const double uploaded=matrix[column][row];
                if (!std::isfinite(uploaded) || (uploaded!=0.0 && std::abs(uploaded)<std::numeric_limits<float>::min())) return std::nullopt;
                if (std::abs(uploaded)*maximumWeightSum > double(std::numeric_limits<float>::max())/128.0) return std::nullopt;
                const double value=uploaded/double(matrix[3][3]);
                if(std::abs(value)*result.m_MaximumWeightSum>double(std::numeric_limits<float>::max())/128.0) return std::nullopt;
                const double delta=value-double(column==row);
                result.m_MinimumDelta[column][row]=std::min(result.m_MinimumDelta[column][row],delta);
                result.m_MaximumDelta[column][row]=std::max(result.m_MaximumDelta[column][row],delta);
                result.m_MaximumAbsolute[column][row]=std::max(result.m_MaximumAbsolute[column][row],std::abs(value));
            }
        }
        return result;
    }

    std::optional<VansRasterPrimitiveCluster> VansRasterSkinningBounds::Deform(
        const VansRasterPrimitiveCluster& source,bool halfPrecisionPositions) const
    {
        glm::dvec3 lower(source.minimum),upper(source.maximum);
        for (int axis=0;axis<3;++axis)
            if (!std::isfinite(lower[axis]) || !std::isfinite(upper[axis]) || lower[axis]>upper[axis]) return std::nullopt;
        const auto magnitude=glm::max(glm::abs(lower),glm::abs(upper));
        if (halfPrecisionPositions && glm::any(glm::greaterThan(magnitude,glm::dvec3(65504.0)))) return std::nullopt;
        const auto padding=(magnitude+1.0)*(32.0*std::numeric_limits<float>::epsilon())+
            (halfPrecisionPositions ? magnitude/1024.0+glm::dvec3(1.0/16777216.0) : glm::dvec3(0));
        lower-=padding;upper+=padding;
        const auto absoluteInput=glm::max(glm::abs(lower),glm::abs(upper));
        VansRasterPrimitiveCluster result=source;
        for (int row=0;row<3;++row)
        {
            double minimum=lower[row]+m_MinimumDelta[3][row],maximum=upper[row]+m_MaximumDelta[3][row];
            double arithmeticMagnitude=m_MaximumAbsolute[3][row];
            for (int column=0;column<3;++column)
            {
                const double a=m_MinimumDelta[column][row],b=m_MaximumDelta[column][row];
                minimum+=std::min({a*lower[column],a*upper[column],b*lower[column],b*upper[column]});
                maximum+=std::max({a*lower[column],a*upper[column],b*lower[column],b*upper[column]});
                arithmeticMagnitude+=m_MaximumAbsolute[column][row]*absoluteInput[column];
            }
            if (!std::isfinite(arithmeticMagnitude) ||
                arithmeticMagnitude*m_MaximumWeightSum > double(std::numeric_limits<float>::max())/128.0) return std::nullopt;
            // Four weighted matrix additions, matvec, division by their positive
            // homogeneous sum, and gradual-underflow/flush-to-zero allowance.
            const double guard=128.0*(std::numeric_limits<float>::epsilon()*(arithmeticMagnitude+1.0)+
                std::numeric_limits<float>::min()*(glm::length(absoluteInput)+1.0)/m_MinimumWeightSum);
            minimum-=guard;maximum+=guard;
            if (!std::isfinite(minimum) || !std::isfinite(maximum) ||
                minimum < -double(std::numeric_limits<float>::max()) || maximum > double(std::numeric_limits<float>::max())) return std::nullopt;
            result.minimum[row]=static_cast<float>(minimum);result.maximum[row]=static_cast<float>(maximum);
            if (double(result.minimum[row])>minimum) result.minimum[row]=std::nextafter(result.minimum[row],-std::numeric_limits<float>::infinity());
            if (double(result.maximum[row])<maximum) result.maximum[row]=std::nextafter(result.maximum[row],std::numeric_limits<float>::infinity());
        }
        return result;
    }

    VansRasterBoundsProjector::VansRasterBoundsProjector(const glm::mat4& model,
        const glm::mat4& view, const glm::mat4& projection,
        std::uint32_t width, std::uint32_t height, float nearPlane,
        bool halfPrecisionPositions, glm::dvec2 homogeneousScaleRange)
        : m_Width(width), m_Height(height), m_NearPlane(nearPlane),
          m_HomogeneousScaleRange(homogeneousScaleRange),
          m_HalfPrecisionPositions(halfPrecisionPositions), m_Valid(false)
    {
        const auto finiteMatrix = [](const glm::mat4& value)
        {
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
                if (!std::isfinite(value[c][r]) || (value[c][r]!=0.0f && std::abs(value[c][r])<std::numeric_limits<float>::min())) return false;
            return true;
        };
        const auto absolute=[](glm::dmat4 matrix) {
            for(int c=0;c<4;++c) for(int r=0;r<4;++r) matrix[c][r]=std::abs(matrix[c][r]);
            return matrix;
        };
        m_ViewFromLocal=glm::dmat4(view)*glm::dmat4(model);
        m_ClipFromLocal=glm::dmat4(projection)*m_ViewFromLocal;
        m_AbsoluteModel=absolute(glm::dmat4(model));
        m_AbsoluteViewFromLocal=absolute(glm::dmat4(view))*m_AbsoluteModel;
        m_AbsoluteClipFromLocal=absolute(glm::dmat4(projection))*m_AbsoluteViewFromLocal;
        m_Valid = width && height && std::isfinite(homogeneousScaleRange.x) && std::isfinite(homogeneousScaleRange.y) &&
            homogeneousScaleRange.x>0.0 && homogeneousScaleRange.y>=homogeneousScaleRange.x &&
            finiteMatrix(model) && finiteMatrix(view) && finiteMatrix(projection) && finiteMatrix(projection*view) &&
            std::isfinite(nearPlane) && nearPlane > 0.0f &&
            model[0][3] == 0.0f && model[1][3] == 0.0f && model[2][3] == 0.0f && model[3][3] == 1.0f;
    }

    std::optional<VansRasterPixelBounds> VansRasterBoundsProjector::Project(const VansRenderOBB& local) const
    {
        const auto finite=[](const glm::vec3& value)
        { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
        if(!local.IsValid() || !finite(local.axisX) || !finite(local.axisY) || !finite(local.axisZ)) return std::nullopt;
        return ProjectAABB(local.center,glm::abs(local.axisX)*local.halfExtent.x+
            glm::abs(local.axisY)*local.halfExtent.y+glm::abs(local.axisZ)*local.halfExtent.z);
    }

    std::optional<VansRasterPixelBounds> VansRasterBoundsProjector::Project(const VansRasterPrimitiveCluster& cluster) const
    {
        if(glm::any(glm::lessThan(cluster.maximum,cluster.minimum))) return std::nullopt;
        return ProjectAABB((cluster.minimum+cluster.maximum)*.5f,(cluster.maximum-cluster.minimum)*.5f);
    }

    std::optional<VansRasterPixelBounds> VansRasterBoundsProjector::ProjectAABB(
        const glm::vec3& center,const glm::vec3& extent) const
    {
        const auto finite=[](const glm::vec3& value)
        { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
        if(!m_Valid || !finite(center) || !finite(extent)) return std::nullopt;
        const auto magnitude=glm::abs(center)+extent;
        if(!finite(magnitude) || (m_HalfPrecisionPositions && glm::any(glm::greaterThan(magnitude,glm::vec3(65504.f))))) return std::nullopt;
        // The same local OBB/float and full-half-ULP padding encloses actual
        // uploaded positions. Transform only its center and three generators;
        // no world OBB normalization or repeated view/projection products.
        const auto padding=(magnitude+glm::vec3(1))*(32.f*std::numeric_limits<float>::epsilon())+
            (m_HalfPrecisionPositions ? magnitude*(1.f/1024.f)+glm::vec3(1.f/16777216.f) : glm::vec3(0));
        const glm::dvec3 paddedExtent(extent+padding);
        const glm::dvec4 localMagnitude(glm::dvec3(magnitude+padding),1.0);
        constexpr double floatGuard=128.0*std::numeric_limits<float>::epsilon();
        const auto modelMagnitude=m_AbsoluteModel*localMagnitude;
        const auto viewMagnitude=m_AbsoluteViewFromLocal*localMagnitude;
        const auto clipMagnitude=m_AbsoluteClipFromLocal*localMagnitude;
        for(const auto* bound:{&modelMagnitude,&viewMagnitude,&clipMagnitude})
            for(int i=0;i<4;++i)
                if(!std::isfinite((*bound)[i]) || (*bound)[i]*std::max(1.0,m_HomogeneousScaleRange.y)>std::numeric_limits<float>::max() ||
                    ((*bound)[i]>0.0 && (*bound)[i]*std::min(1.0,m_HomogeneousScaleRange.x)<128.0*std::numeric_limits<float>::min()/std::numeric_limits<float>::epsilon())) return std::nullopt;
        const auto clipError=clipMagnitude*floatGuard;
        const auto clipCenter=m_ClipFromLocal*glm::dvec4(glm::dvec3(center),1.0);
        const auto x=m_ClipFromLocal[0]*paddedExtent.x;
        const auto y=m_ClipFromLocal[1]*paddedExtent.y;
        const auto z=m_ClipFromLocal[2]*paddedExtent.z;
        const double wRadius=std::abs(x.w)+std::abs(y.w)+std::abs(z.w)+clipError.w;
        // A plane cannot exclude a box whose center is inside it. Only outside
        // centers need the tight generator support (w-z remains correlated).
        const auto outside=[&](unsigned a,unsigned b,double sign)
        {
            const double plane=clipCenter[a]+sign*clipCenter[b];
            return plane<0.0 && plane+std::abs(x[a]+sign*x[b])+std::abs(y[a]+sign*y[b])+
                std::abs(z[a]+sign*z[b])+clipError[a]+clipError[b]<0.0;
        };
        if(outside(3,0,1) || outside(3,0,-1) || outside(3,1,1) || outside(3,1,-1) ||
            (clipCenter.z<0.0 && clipCenter.z+std::abs(x.z)+std::abs(y.z)+std::abs(z.z)+clipError.z<0.0) ||
            outside(3,2,-1) || (clipCenter.w<0.0 && clipCenter.w+wRadius<0.0)) return VansRasterPixelBounds{0,0,0,0};
        const auto viewCenter=m_ViewFromLocal*glm::dvec4(glm::dvec3(center),1.0);
        const double viewRadius=std::abs(m_ViewFromLocal[0].z)*paddedExtent.x+
            std::abs(m_ViewFromLocal[1].z)*paddedExtent.y+std::abs(m_ViewFromLocal[2].z)*paddedExtent.z;
        const double minimumW=clipCenter.w-wRadius;
        if(viewCenter.z+viewRadius+floatGuard*viewMagnitude.z>=-m_NearPlane || minimumW<=.0001) return std::nullopt;
        // x64 already guarantees SSE2. Evaluate the two X signs together;
        // this changes neither the eight corners nor their error enclosure.
        const auto xOffsets=_mm_set_pd(x.x,-x.x),yOffsets=_mm_set_pd(x.y,-x.y),wOffsets=_mm_set_pd(x.w,-x.w);
        const auto ones=_mm_set1_pd(1.0),largest=_mm_set1_pd(std::numeric_limits<double>::max());
        auto minimumX=largest,minimumY=largest,maximumX=_mm_sub_pd(_mm_setzero_pd(),largest),maximumY=maximumX;
        for(unsigned pair=0;pair<4;++pair)
        {
            const auto base=clipCenter+(pair&1 ? y : -y)+(pair&2 ? z : -z);
            const auto inverseW=_mm_div_pd(ones,_mm_add_pd(_mm_set1_pd(base.w),wOffsets));
            const auto px=_mm_mul_pd(_mm_add_pd(_mm_set1_pd(base.x),xOffsets),inverseW);
            const auto py=_mm_mul_pd(_mm_add_pd(_mm_set1_pd(base.y),yOffsets),inverseW);
            minimumX=_mm_min_pd(minimumX,px);maximumX=_mm_max_pd(maximumX,px);
            minimumY=_mm_min_pd(minimumY,py);maximumY=_mm_max_pd(maximumY,py);
        }
        const double minX=_mm_cvtsd_f64(_mm_min_pd(minimumX,_mm_shuffle_pd(minimumX,minimumX,1)));
        const double maxX=_mm_cvtsd_f64(_mm_max_pd(maximumX,_mm_shuffle_pd(maximumX,maximumX,1)));
        const double minY=_mm_cvtsd_f64(_mm_min_pd(minimumY,_mm_shuffle_pd(minimumY,minimumY,1)));
        const double maxY=_mm_cvtsd_f64(_mm_max_pd(maximumY,_mm_shuffle_pd(maximumY,maximumY,1)));
        // For r=x/w, |delta r| <= (Ex+max|r|*Ew)/min(w-Ew).
        // With positive w, exact projected extrema occur at box corners.
        const double errorX=(clipError.x+std::max(std::abs(minX),std::abs(maxX))*clipError.w)/minimumW;
        const double errorY=(clipError.y+std::max(std::abs(minY),std::abs(maxY))*clipError.w)/minimumW;
        const double left=((minX-errorX)*.5+.5)*m_Width,right=((maxX+errorX)*.5+.5)*m_Width;
        const double top=(.5-(maxY+errorY)*.5)*m_Height,bottom=(.5-(minY-errorY)*.5)*m_Height;
        if(left>=double(m_Width)+1.0 || right<=-1.0 || top>=double(m_Height)+1.0 || bottom<=-1.0) return std::nullopt;
        // Nonnegative truncation is floor. Add the fractional bit for ceil;
        // widen before adding the raster guard, including UINT32_MAX extents.
        const auto lower=[](double value,std::uint32_t limit) {
            const auto pixel=static_cast<std::uint32_t>(std::clamp(value,0.0,double(limit)));
            return pixel ? pixel-1u : 0u;
        };
        const auto upper=[](double value,std::uint32_t limit) {
            value=std::clamp(value,0.0,double(limit));
            const auto pixel=static_cast<std::uint32_t>(value);
            return static_cast<std::uint32_t>(std::min<std::uint64_t>(limit,std::uint64_t(pixel)+1u+(double(pixel)<value)));
        };
        const auto x0=lower(left,m_Width),x1=upper(right,m_Width),y0=lower(top,m_Height),y1=upper(bottom,m_Height);
        if(!(x1>x0 && y1>y0)) return std::nullopt;
        return VansRasterPixelBounds{x0,y0,x1-x0,y1-y0};
    }
}
