#include "Public/VansUIComponentRegistry.h"

#include "Public/VansUIComponent.h"
#include "Public/VansUISystem.h"
#include "Serialization/VansUIComponentConfigReader.h"
#include "Serialization/VansUIDocumentValidator.h"
#include "VansUIAssetResolver.h"
#include "../Util/VansLog.h"

#include <utility>
#include <vector>

namespace VansRuntime
{
    VansUIComponentRegistry& VansUIComponentRegistry::Get()
    {
        static VansUIComponentRegistry registry;
        return registry;
    }

    std::shared_ptr<VansUIComponentInstance> VansUIComponentRegistry::LoadComponent(
        const std::string& configAssetGuid)
    {
        std::string error;
        auto component = CreateComponent(configAssetGuid, VansUIDocumentUsage::Scene, error);
        if (component)
            m_Components.emplace(component->GetHandleId(), component);
        else
            VANS_LOG_ERROR("[RuntimeUI] " << configAssetGuid << ": " << error);
        return component;
    }

    std::shared_ptr<VansUIComponentInstance> VansUIComponentRegistry::LoadComponentPreview(
        const std::string& configAssetGuid, std::string& error)
    {
        return CreateComponent(configAssetGuid, VansUIDocumentUsage::Offscreen, error);
    }

    std::shared_ptr<VansUIComponentInstance> VansUIComponentRegistry::CreateComponent(
        const std::string& configAssetGuid, VansUIDocumentUsage usage, std::string& error)
    {
        error.clear();
        std::shared_ptr<const VansUIAssetDocument> document;
        if (!VansUIAssetResolver::ResolveDocument(
            configAssetGuid, Vans::VansAssetType::UIComponent, document, error))
            return nullptr;

        VansUIComponentConfig config;
        config.sourceAssetGuid = configAssetGuid;
        std::vector<std::string> diagnostics;
        if (!VansUIComponentConfigReader::Read(document->root, config, diagnostics) ||
            !VansUIDocumentValidator::ValidateComponentConfig(config, diagnostics))
        {
            for (const auto& diagnostic : diagnostics)
            {
                if (!error.empty())
                    error += '\n';
                error += diagnostic;
            }
            return nullptr;
        }

        auto uiDocument = VansUISystem::Get().LoadDocument(config.xamlAssetGuid, usage);
        if (!uiDocument)
        {
            error = "Failed to load UI component XAML " + config.xamlAssetGuid;
            return nullptr;
        }

        return std::make_shared<VansUIComponentInstance>(
            usage == VansUIDocumentUsage::Scene ? AllocateUIHandle() : kInvalidUIHandle,
            std::move(config),
            std::move(uiDocument));
    }

    std::shared_ptr<VansUIComponentInstance> VansUIComponentRegistry::GetComponent(
        VansUIHandleId handle) const
    {
        const auto it = m_Components.find(handle);
        return it != m_Components.end() ? it->second : nullptr;
    }

    void VansUIComponentRegistry::CloseComponent(VansUIHandleId handle)
    {
        const auto it = m_Components.find(handle);
        if (it == m_Components.end())
            return;

        if (it->second)
        {
            if (auto document = it->second->GetDocument())
                VansUISystem::Get().UnloadDocument(document);
            it->second->Close();
        }
        m_Components.erase(it);
    }

    void VansUIComponentRegistry::CloseAll()
    {
        std::vector<VansUIHandleId> handles;
        handles.reserve(m_Components.size());
        for (const auto& [handle, component] : m_Components)
        {
            (void)component;
            handles.push_back(handle);
        }
        for (VansUIHandleId handle : handles)
            CloseComponent(handle);
    }
}
