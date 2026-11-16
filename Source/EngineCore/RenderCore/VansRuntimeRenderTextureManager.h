#pragma once

#include "VulkanCore/VansTexture.h"
#include <unordered_map>
#include <string>

namespace VansGraphics
{
	class VansRuntimeRenderTextureManager
	{
	public:
		bool Add(const std::string& name, VansTexture* texture, bool replaceExisting = true);

		VansTexture* Get(const std::string& name) const;

		bool Has(const std::string& name) const;

		bool Remove(const std::string& name);
        // 将已完成初始化的候选资源移交给另一注册表，不释放纹理。
        VansTexture* Release(const std::string& name);

		void Clear();

	private:
		std::unordered_map<std::string, VansTexture*> m_RuntimeRenderTextures;
	};
}
