#pragma once

#include "VansUIRuntimeHandles.h"

#include <memory>
#include <string>
#include <unordered_map>

namespace VansRuntime
{
    class VansUIComponentInstance;
    enum class VansUIDocumentUsage;

    class VansUIComponentRegistry
    {
    public:
        static VansUIComponentRegistry& Get();

        std::shared_ptr<VansUIComponentInstance> LoadComponent(const std::string& assetGuid);
        std::shared_ptr<VansUIComponentInstance> LoadComponentPreview(
            const std::string& assetGuid, std::string& error);
        std::shared_ptr<VansUIComponentInstance> GetComponent(VansUIHandleId handle) const;
        void CloseComponent(VansUIHandleId handle);
        void CloseAll();

    private:
        VansUIComponentRegistry() = default;

        std::shared_ptr<VansUIComponentInstance> CreateComponent(
            const std::string& assetGuid, VansUIDocumentUsage usage, std::string& error);
        std::unordered_map<VansUIHandleId, std::shared_ptr<VansUIComponentInstance>> m_Components;
    };
}
