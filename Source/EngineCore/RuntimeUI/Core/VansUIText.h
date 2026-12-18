#pragma once
#include "../Public/VansUIDrawFrame.h"
#include <string>

namespace VansRuntime
{
    struct VansUIFont
    {
        std::string family = "Segoe UI";
        float size = 12, lineHeight = 0;
        int weight = 400;
        bool wrap = false;
        float alignment = 0;
    };

    struct VansUIGlyph
    {
        VansUITexturePtr mask;
        VansUIRect box;
    };

    struct VansUITextLayout
    {
        VansUIPoint size;
        std::vector<VansUIGlyph> glyphs;
        // 插入位置使用 UTF-8 字节偏移，只记录合法簇边界。
        struct VansUIStop
        {
            size_t offset;
            float x, y, height;
        };
        std::vector<VansUIStop> stops;
    };

    class VansUITextService
    {
    public:
        virtual ~VansUITextService() = default;
        virtual std::shared_ptr<const VansUITextLayout> Shape(const VansUIFont& font,
            const std::string& text, float maxWidth, float scale, bool editable) = 0;
    };

    std::shared_ptr<VansUITextService> CreateVansUITextService(
        const std::vector<std::shared_ptr<const std::vector<std::uint8_t>>>& fonts = {});
}
