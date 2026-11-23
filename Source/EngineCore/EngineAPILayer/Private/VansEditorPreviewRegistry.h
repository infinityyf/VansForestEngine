#pragma once
#include "../Public/EngineDTOs.h"
#include "VansEditorTextureBridge.h"
#include "../../RenderCore/VansRenderSystem.h"
#include "../../RenderCore/VulkanCore/VansVKDevice.h"
#include "../../RenderCore/VulkanCore/VansVKPreviewTextureSink.h"
#include "../../RenderCore/VulkanCore/VansTexture.h"
#include "../../Util/VansLog.h"
#include "../../RuntimeCore/VansThreadContract.h"
#include <functional>
#include <exception>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Vans::EditorAPI
{
	class VansEditorPreviewRegistry final : public VansGraphics::IVansVKPreviewTextureSink
	{
	public:
		using RegistrationId = std::uint64_t;
		void BindRenderSystem(VansGraphics::VansRenderSystem* renderSystem)
		{
			m_RenderSystem = renderSystem;
			m_MainThreadId = std::this_thread::get_id();
		}

		struct PreviewTextureCache
		{
			RenderTextureId id = 0;
			VkImage image = VK_NULL_HANDLE;
			VkImageView imageView = VK_NULL_HANDLE;
			VkImageView opaqueView = VK_NULL_HANDLE;
			VkSampler sampler = VK_NULL_HANDLE;
			VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
			EditorTextureHandle texture = nullptr;
			RegistrationId registration = 0;
		};

		struct SinglePreviewCache
		{
			VansGraphics::VansTexture* sourceTexture = nullptr;
			VkImage image = VK_NULL_HANDLE;
			VkImageView imageView = VK_NULL_HANDLE;
			VkSampler sampler = VK_NULL_HANDLE;
			EditorTextureHandle texture = nullptr;
			RegistrationId registration = 0;
		};

		RegistrationId ReserveRegistrationId()
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_NextRegistrationId++;
		}

		RegistrationId RegisterTextureFromMain(
			std::string owner, VansGraphics::VansVKImage& image, VkSampler sampler,
			VkImageView imageView, VkImageLayout layout, EditorTextureHandle& texture,
			std::uint32_t mipLevel = 0)
		{
			VANS_ASSERT_MAIN_THREAD();
			texture = nullptr;
			if (!m_RenderSystem) return 0;
			// 仅首次注册或源代际/视图变化进入维护事务；普通帧复用原注册。
			class RegistrationTransaction final : public VansGraphics::IVansRenderThreadTransaction
			{
			public:
				RegistrationTransaction(VansEditorPreviewRegistry& registry, std::string owner,
					VansGraphics::VansVKImage& image, VkSampler sampler, VkImageView view,
					VkImageLayout layout, EditorTextureHandle& texture, std::uint32_t mip,
					RegistrationId& registration)
					: m_Registry(registry), m_Owner(std::move(owner)), m_Image(image), m_Sampler(sampler),
					  m_View(view), m_Layout(layout), m_Texture(texture), m_Mip(mip), m_Registration(registration) {}
				// 只分配新的 descriptor 并保活原生分配，不改图像/已提交 descriptor。
				// 不等待 GPU，也不能提前消费本 UI 帧尚待提交的旧纹理退役。
				bool RequiresIdle() const override { return false; }
				bool Execute(VansGraphics::VansGraphicsDevice&) override
				{
					m_Registration = m_Registry.RegisterTexture(std::move(m_Owner), m_Image,
						m_Sampler, m_View, m_Layout, m_Texture, m_Mip);
					return m_Registration != 0;
				}
			private:
				VansEditorPreviewRegistry& m_Registry;
				std::string m_Owner;
				VansGraphics::VansVKImage& m_Image;
				VkSampler m_Sampler;
				VkImageView m_View;
				VkImageLayout m_Layout;
				EditorTextureHandle& m_Texture;
				std::uint32_t m_Mip;
				RegistrationId& m_Registration;
			};
			RegistrationId registration = 0;
			if (!m_RenderSystem->ExecuteRenderThreadTransaction(std::make_unique<RegistrationTransaction>(
				*this, std::move(owner), image, sampler, imageView, layout, texture, mipLevel, registration)))
				return 0;
			return registration;
		}

		RegistrationId RegisterTexture(
			std::string owner,
			VansGraphics::VansVKImage& image,
			VkSampler sampler,
			VkImageView imageView,
			VkImageLayout layout,
			EditorTextureHandle& texture,
			std::uint32_t mipLevel = 0) override
		{
			texture = nullptr;

			texture = Vans::Editor::VansEditorTextureBridge::RegisterTexture(
				image, sampler, imageView, layout, mipLevel);
			if (!texture)
				return 0;

			std::lock_guard<std::mutex> lock(m_Mutex);
			const RegistrationId id = m_NextRegistrationId++;
			m_Registrations.emplace(id, Registration{ std::move(owner), texture });
			return id;
		}

		void ReleaseTextureNow(RegistrationId& id) override
		{
			const EditorTextureHandle texture = TakeTexture(id);
			id = 0;
			if (texture)
				Vans::Editor::VansEditorTextureBridge::RemoveTexture(texture);
		}

		void RetireTexture(
			RegistrationId& id,
			VansGraphics::VansVKDevice* device)
		{
			const EditorTextureHandle texture = TakeTexture(id);
			id = 0;
			if (!texture)
				return;
			RetireResource([texture]()
				{
					Vans::Editor::VansEditorTextureBridge::RemoveTexture(texture);
				}, device);
		}

		void RetireResource(std::function<void()> destroy, VansGraphics::VansVKDevice* device)
		{
			if (m_RenderSystem && std::this_thread::get_id() == m_MainThreadId)
			{
				m_RenderSystem->RetireAfterFrame(std::move(destroy));
				return;
			}
			if (device)
				device->EnqueueDeferredDelete(std::move(destroy));
			else
				destroy();
		}

		void RetireAll(VansGraphics::VansVKDevice* device)
		{
			std::vector<EditorTextureHandle> textures;
			{
				std::lock_guard<std::mutex> lock(m_Mutex);
				textures.reserve(m_Registrations.size());
				for (const auto& [id, registration] : m_Registrations)
				{
					(void)id;
					if (registration.texture)
						textures.push_back(registration.texture);
				}
				m_Registrations.clear();
			}
			for (EditorTextureHandle texture : textures)
			{
				RetireResource([texture]()
					{
						Vans::Editor::VansEditorTextureBridge::RemoveTexture(texture);
					}, device);
			}
		}

		std::size_t RegistrationCount() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_Registrations.size();
		}

		std::vector<PreviewTextureCache> imageCaches;
		SinglePreviewCache viewportCache;
		std::shared_ptr<VansGraphics::IVansRenderFrameTextureBinding> reflectionProbeBinding;

	private:
		struct Registration
		{
			std::string owner;
			EditorTextureHandle texture = nullptr;
		};

		EditorTextureHandle TakeTexture(RegistrationId id)
		{
			if (id == 0)
				return nullptr;
			std::lock_guard<std::mutex> lock(m_Mutex);
			const auto found = m_Registrations.find(id);
			if (found == m_Registrations.end())
				return nullptr;
			const EditorTextureHandle texture = found->second.texture;
			m_Registrations.erase(found);
			return texture;
		}

		mutable std::mutex m_Mutex;
		RegistrationId m_NextRegistrationId = 1;
		std::unordered_map<RegistrationId, Registration> m_Registrations;
		VansGraphics::VansRenderSystem* m_RenderSystem = nullptr;
		std::thread::id m_MainThreadId;
	};

}
