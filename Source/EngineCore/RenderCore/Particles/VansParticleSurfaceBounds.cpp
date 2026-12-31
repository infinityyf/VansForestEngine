#include "VansParticleSurfaceBounds.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/packing.hpp>

namespace VansGraphics
{
    bool VansProjectParticleAxis(const VansParticleRendererConfig& config, const glm::mat4& view,
        const glm::vec3& axis, VansParticleInstanceData& instance)
    {
        if (!config.UsesViewAxis()) return false;
        const glm::vec3 local = glm::mat3(view) * axis;
        const float planar = glm::length(glm::vec2(local));
        const bool beam = config.m_Type == VansParticleRendererType::Beam;
        const float height = beam ? planar :
            std::abs(instance.m_Size)*config.m_LengthScale + planar*config.m_VelocityScale;
        const float depth = beam ? local.z : 0.f;
        // 胶片 XY 方向和裁剪前深度差共用一个属性字。超出 half 范围时拒绝整批，避免无穷位置。
        if (!std::isfinite(height) || !std::isfinite(depth) || height > 65504.f || std::abs(depth) > 65504.f)
            return false;
        const float angle = planar > 1.e-7f ? std::atan2(-local.x, local.y) : 0.f;
        instance.m_Rotation = beam ? angle : instance.m_Rotation+angle;
        instance.m_Padding.x = glm::packHalf2x16({height,depth});
        return std::isfinite(instance.m_Rotation);
    }

    VansRenderOBB VansBuildParticleSurfaceBounds(const VansParticleRendererConfig& config,
        const void* bytes, std::uint32_t count, const glm::mat4& view, float meshRadius)
    {
        const bool mesh=config.m_Type==VansParticleRendererType::Mesh;
        if (mesh && (!(meshRadius>0) || !std::isfinite(meshRadius))) return {};
        if (!bytes || !count || (!mesh && config.m_Type != VansParticleRendererType::Billboard &&
            config.m_Type!=VansParticleRendererType::Decal && config.m_Type!=VansParticleRendererType::Distortion &&
            !config.UsesViewAxis())) return {};
        const auto finite=[](const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        const glm::vec3 right(view[0][0],view[1][0],view[2][0]), up(view[0][1],view[1][1],view[2][1]);
        const float rightLength=glm::length(right),upLength=glm::length(up);
        if (!finite(right) || !finite(up) || !std::isfinite(rightLength) || !std::isfinite(upLength) ||
            rightLength<1e-6f || upLength<1e-6f) return {};
        float envelope=0.707107f*(rightLength+upLength);
        if (config.m_LightingMode==VansParticleLightingMode::SixWayLit) envelope=1.414214f;
        else if (config.m_LightingMode==VansParticleLightingMode::SpriteCard)
        {
            const auto& card=config.m_Card;
            if (!std::isfinite(card.aspectRatio) || !std::isfinite(card.pivotY)) return {};
            // All orientations use either camera rows or normalized decoded
            // axes. This envelope contains every rotated quad corner, pivot
            // and aspect ratio without approximating its center as its extent.
            const auto basis=std::max({1.00001f,rightLength,upLength});
            envelope=basis*(0.707107f+(0.707107f+std::abs(card.pivotY))/std::max(card.aspectRatio,0.01f));
        }
        else if (config.m_LightingMode!=VansParticleLightingMode::UnlitFlipbook &&
                 config.m_LightingMode!=VansParticleLightingMode::ProjectGLSL) return {};
        // Camera-facing geometry has no arbitrary displacement along its
        // normal. Bound its two uploaded camera rows independently, retaining
        // the rotation-independent corner bound used by the general envelope.
        // Fixed-normal cards retain the orientation-independent envelope.
        const bool cameraFacing=config.m_LightingMode!=VansParticleLightingMode::SpriteCard ||
            config.m_Card.orientation==VansParticleCardOrientation::Camera;
        glm::dvec3 cameraRight(right),cameraUp(up);
        if (config.m_LightingMode==VansParticleLightingMode::SixWayLit)
        { cameraRight=glm::normalize(cameraRight); cameraUp=glm::normalize(cameraUp); }
        const double horizontal=0.707107;
        const double vertical=config.m_LightingMode==VansParticleLightingMode::SpriteCard ?
            (horizontal+std::abs(double(config.m_Card.pivotY)))/std::max(double(config.m_Card.aspectRatio),0.01) : horizontal;
        const auto unitExtent=config.m_Type==VansParticleRendererType::Decal ? glm::dvec3(1) :
            mesh ? glm::dvec3(meshRadius) : cameraFacing ? glm::abs(cameraRight)*horizontal+glm::abs(cameraUp)*vertical :
            glm::dvec3(envelope);
        glm::vec3 minimum(std::numeric_limits<float>::max()),maximum(-std::numeric_limits<float>::max());
        const auto* source=static_cast<const std::uint8_t*>(bytes);
        for (std::uint32_t i=0; i<count; ++i)
        {
            VansParticleInstanceData instance;
            std::memcpy(&instance,source+std::size_t(i)*sizeof(instance),sizeof(instance));
            if (!finite(instance.m_WorldPosition) || !std::isfinite(instance.m_Size) || !std::isfinite(instance.m_Rotation)) return {};
            auto extent=std::abs(double(instance.m_Size))*unitExtent;
            if (config.UsesViewAxis())
            {
                const auto span = glm::unpackHalf2x16(instance.m_Padding.x);
                const glm::dvec3 z(view[0][2],view[1][2],view[2][2]);
                if (!std::isfinite(span.x) || !std::isfinite(span.y) || !std::isfinite(glm::length(z))) return {};
                const double reach = config.m_LightingMode==VansParticleLightingMode::SpriteCard ?
                    (0.5+std::abs(double(config.m_Card.pivotY))) / std::max(double(config.m_Card.aspectRatio),0.01) : .5;
                // 包围旋转后两个局部基，包含光束沿视线的深度跨度。
                extent = (glm::abs(cameraRight)+glm::abs(cameraUp)) *
                    (.5*std::abs(double(instance.m_Size))+reach*std::abs(double(span.x))) +
                    glm::abs(z)*(reach*std::abs(double(span.y)));
            }
            const glm::dvec3 position(instance.m_WorldPosition);
            // Allow float normalization, scalar arithmetic and addition to the
            // uploaded world position; round both final endpoints outwards.
            const auto guard=64.0*std::numeric_limits<float>::epsilon()*(glm::abs(position)+extent+1.0);
            const auto lower=position-extent-guard,upper=position+extent+guard;
            auto low=glm::vec3(lower),high=glm::vec3(upper);
            for (int axis=0;axis<3;++axis)
            {
                if(double(low[axis])>lower[axis]) low[axis]=std::nextafter(low[axis],-std::numeric_limits<float>::infinity());
                if(double(high[axis])<upper[axis]) high[axis]=std::nextafter(high[axis],std::numeric_limits<float>::infinity());
            }
            if (!finite(low) || !finite(high)) return {};
            minimum=glm::min(minimum,low); maximum=glm::max(maximum,high);
        }
        VansRenderOBB bounds;
        bounds.center=minimum*0.5f+maximum*0.5f; bounds.halfExtent=maximum*0.5f-minimum*0.5f;
        bounds.valid=finite(bounds.center) && finite(bounds.halfExtent);
        return bounds;
    }
}
