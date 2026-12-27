#pragma once
#include "VansVKResourceLifetime.h"
#include "VansVKCommandBuffer.h"
#include <utility>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace VansGraphics
{
    // The immediate command has its own fence. A frame-slot retirement cannot
    // retire its copies. Keep native allocations alive across a failed wait.
    class VansVKReadbackRetirement
    {
    public:
        bool Pending() const { return bool(m_Destination); }

        VansVKCommandBuffer& Borrow(VansVKCommandBuffer& command, bool lost) const
        {
            if (Pending() || lost)
                throw std::runtime_error("Immediate command unavailable after failed readback or device loss");
            return command;
        }

        // Only a successful fence or the device owner's idle/drained-loss result
        // can end the lease. A late retirement never publishes the old bytes.
        VkResult Retire(VkDevice device, VansVKCommandBuffer& command, VkResult completion);

        template<class Buffer>
        VkResult Complete(VkDevice device, VkQueue queue, VansVKCommandBuffer& command,
            VansVKResourceLifetime::Lease source, Buffer& buffer, VkDeviceSize bytes, std::vector<uint8_t>& output)
        {
            output.clear();
            if (Pending() || !source || !bytes || bytes > buffer.GetBufferSize() ||
                !command.m_CommandBufferFinishSubmitFence || !command.EndCommandBufferRecord())
                return VK_ERROR_INITIALIZATION_FAILED;
            auto destination = buffer.RetainNativeResources();
            if (!destination) return VK_ERROR_INITIALIZATION_FAILED;
            const auto result = SubmitAndWait(device, queue, command, std::move(source), std::move(destination));
            if (result != VK_SUCCESS) return result;
            const auto invalidated = buffer.InvalidateMappedRange(0, bytes);
            if (invalidated != VK_SUCCESS) return invalidated;
            const auto* begin = static_cast<const uint8_t*>(buffer.GetMappedPtr());
            if (!begin) return VK_ERROR_MEMORY_MAP_FAILED;
            output.assign(begin, begin + size_t(bytes));
            return VK_SUCCESS;
        }

    private:
        VkResult SubmitAndWait(VkDevice device, VkQueue queue, VansVKCommandBuffer& command,
            VansVKResourceLifetime::Lease source, VansVKResourceLifetime::Lease destination);
        VansVKResourceLifetime::Lease m_Source{};
        VansVKResourceLifetime::Lease m_Destination;
    };
}
