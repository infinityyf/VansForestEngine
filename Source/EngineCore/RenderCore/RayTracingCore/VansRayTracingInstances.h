#pragma once

#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace VansGraphics
{
// 每个 TLAS 帧槽独占一份。BLAS 原址更新仍须刷新 TLAS 包围盒，实例输入却可能完全没变。
class VansRayTracingInstances final
{
    using Row = VkAccelerationStructureInstanceKHR;
    static_assert(sizeof(Row) == 64);
public:
    VansRayTracingInstances() = default;
    VansRayTracingInstances(const VansRayTracingInstances&) = delete;
    VansRayTracingInstances& operator=(const VansRayTracingInstances&) = delete;
    const std::vector<Row>& Rows() const { return m_Rows; }

    void Assign(std::vector<Row> rows)
    {
        m_Rows = std::move(rows);
        m_First = 0;
        m_End = m_Rows.size();
    }

    void Append(const Row& row)
    {
        m_Rows.push_back(row);
        Mark(m_Rows.size() - 1);
    }

    void SetReference(std::size_t index, VkDeviceAddress address)
    {
        auto& current = m_Rows.at(index).accelerationStructureReference;
        if (current == address) return;
        current = address;
        Mark(index);
    }

    void SetTransform(std::size_t index, const VkTransformMatrixKHR& transform)
    {
        auto& current = m_Rows.at(index).transform;
        if (std::memcmp(&current, &transform, sizeof(current)) == 0) return;
        current = transform;
        Mark(index);
    }

    // 槽已退休，主机写成功即生效。提交失败不撤销主机写，首次构建或重试仍全量上传。
    // 合并为单个连续区间，避免分散修改产生多次映射与刷新。
    template<class Buffer>
    bool Upload(Buffer& buffer, bool update)
    {
        if (m_Rows.empty() || buffer.GetBufferSize() != sizeof(Row) * m_Rows.size()) return false;
        if (update && !m_End) return true;
        const auto first = update ? m_First : 0;
        const auto end = update ? m_End : m_Rows.size();
        // PT creates placeholder rows before its per-slot BLAS builds. Resolve
        // them before the first upload. A zero reference would be an inactive
        // primitive, which cannot be made active later by an in-place update.
        for (auto i = first; i < end; ++i)
        {
            const auto& row = m_Rows[i];
            if (!row.accelerationStructureReference || row.accelerationStructureReference % 256)
                throw std::runtime_error("Missing or misaligned BLAS reference in TLAS row " + std::to_string(i));
            if (!ValidTransform(row.transform))
                throw std::runtime_error("Non-finite or singular transform in TLAS row " + std::to_string(i));
        }
        if (!buffer.SetBufferData(m_Rows.data() + first, first * sizeof(Row), (end - first) * sizeof(Row)))
            return false;
        m_First = m_Rows.size();
        m_End = 0;
        return true;
    }
private:
    static bool ValidTransform(const VkTransformMatrixKHR& transform)
    {
        const auto& m = transform.matrix;
        // Inspect IEEE-754 exponents so invalid components are caught even
        // under fast floating-point compilation, without a CRT call per float.
        static_assert(sizeof(float) == sizeof(std::uint32_t));
        for (const auto& row : m)
            for (const float value : row)
            {
                std::uint32_t bits;
                std::memcpy(&bits, &value, sizeof(bits));
                if ((bits & 0x7f800000u) == 0x7f800000u) return false;
            }
        // Use double for the determinant. Small authored scales and reflected
        // instances are legal, so there is no absolute scale cutoff.
        const double x = double(m[1][1])*m[2][2] - double(m[1][2])*m[2][1];
        const double y = double(m[1][2])*m[2][0] - double(m[1][0])*m[2][2];
        const double z = double(m[1][0])*m[2][1] - double(m[1][1])*m[2][0];
        return m[0][0]*x + m[0][1]*y + m[0][2]*z != 0.0;
    }

    void Mark(std::size_t index)
    {
        m_First = std::min(m_First, index);
        m_End = std::max(m_End, index + 1);
    }

    std::vector<Row> m_Rows;
    std::size_t m_First = 0, m_End = 0;
};
}
