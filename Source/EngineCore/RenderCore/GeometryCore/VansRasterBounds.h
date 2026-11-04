#pragma once

#include "../VansRenderBounds.h"
#include <optional>
#include <vector>

namespace VansGraphics
{
    struct VansRasterPixelBounds
    {
        std::uint32_t x, y, width, height;
    };

    // 绘制几何的保守局部包围；只用于可见性/空间筛选，不决定记录容量。
    struct VansRasterPrimitiveCluster
    {
        glm::vec3 minimum, maximum;
        std::uint32_t primitiveCount;
    };

    // Positive weighted affine transforms are a projective convex combination.
    // Keep the source position and bound only transform deltas, including float
    // evaluation/normalization error; no CPU vertex/index arrays are retained.
    class VansRasterSkinningBounds
    {
    public:
        static std::optional<VansRasterSkinningBounds> Build(const std::vector<glm::mat4>& transforms,
            double minimumWeightSum, double maximumWeightSum);
        std::optional<VansRasterPrimitiveCluster> Deform(const VansRasterPrimitiveCluster& source,
            bool halfPrecisionPositions) const;
        glm::dvec2 HomogeneousScaleRange() const { return {m_MinimumWeightSum, m_MaximumWeightSum}; }
    private:
        glm::dmat4 m_MinimumDelta{}, m_MaximumDelta{}, m_MaximumAbsolute{};
        double m_MinimumWeightSum = 0.0, m_MaximumWeightSum = 0.0;
    };

    // 一次复制并校验当前 draw 的矩阵；同一节点的全部几何簇复用这个只读投影器。
    // 深度裁剪启用的 Vulkan clip 下可证明完全不可见时返回零面积；未知、未能排除的近裁面
    // 相交或非有限输入返回 nullopt，调用方继续保留完整视图。
    class VansRasterBoundsProjector
    {
    public:
        VansRasterBoundsProjector(const glm::mat4& localToWorld,
            const glm::mat4& view, const glm::mat4& projection,
            std::uint32_t width, std::uint32_t height, float nearPlane,
            bool halfPrecisionPositions, glm::dvec2 homogeneousScaleRange = glm::dvec2(1.0));
        std::optional<VansRasterPixelBounds> Project(const VansRenderOBB& localBounds) const;
        std::optional<VansRasterPixelBounds> Project(const VansRasterPrimitiveCluster& cluster) const;

    private:
        std::optional<VansRasterPixelBounds> ProjectAABB(const glm::vec3& center,const glm::vec3& extent) const;
        glm::dmat4 m_ViewFromLocal,m_ClipFromLocal,m_AbsoluteModel,m_AbsoluteViewFromLocal,m_AbsoluteClipFromLocal;
        std::uint32_t m_Width, m_Height;
        float m_NearPlane;
        glm::dvec2 m_HomogeneousScaleRange;
        bool m_HalfPrecisionPositions, m_Valid;
    };

}
