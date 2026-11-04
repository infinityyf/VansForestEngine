#pragma once

#include "AudioDTOs.h"

#include <filesystem>
#include <string>

namespace Vans::EditorAPI
{
    // 调用方独占会话，必须在音频服务关闭前释放；创建 API 不持有会话状态。
    class IAudioPreviewSession
    {
    public:
        virtual ~IAudioPreviewSession() = default;
        virtual bool Play(const std::filesystem::path& filePath, const AudioPreviewSettings& settings, std::string& error) = 0;
        virtual void Stop() = 0;
        virtual void Tick() = 0;
        virtual bool IsPlaying() const = 0;
        virtual const std::filesystem::path& CurrentPath() const = 0;
    };
}
