#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace VansRuntime
{
    struct VansUIPoint
    {
        float x = 0, y = 0;
    };

    struct VansUIRect
    {
        float x = 0, y = 0, w = 0, h = 0;
        bool Contains(VansUIPoint p) const
        {
            return p.x >= x && p.y >= y && p.x < x+w && p.y < y+h;
        }
    };

    struct VansUITransform
    {
        float a = 1, b = 0, c = 0, d = 1, x = 0, y = 0;
        VansUIPoint Apply(float px, float py) const { return {a*px+c*py+x, b*px+d*py+y}; }
        bool Inverse(VansUIPoint p, VansUIPoint& local) const
        {
            float det = a*d-b*c;
            if (std::abs(det) < 1e-8f) return false;
            p.x -= x;
            p.y -= y;
            local = {(d*p.x-c*p.y)/det, (a*p.y-b*p.x)/det};
            return true;
        }
        VansUITransform operator*(VansUITransform t) const
        {
            return {a*t.a+c*t.b, b*t.a+d*t.b, a*t.c+c*t.d, b*t.c+d*t.d, a*t.x+c*t.y+x, b*t.x+d*t.y+y};
        }
        static VansUITransform Move(float x, float y) { return {1,0,0,1,x,y}; }
        static VansUITransform Scale(float x, float y) { return {x,0,0,y,0,0}; }
    };

    // 发布后像素只读。单通道存覆盖率，四通道存直通 RGBA，均按行紧排。
    struct VansUITexture
    {
        std::uint32_t width = 0, height = 0, channels = 1;
        std::vector<std::uint8_t> pixels;
        bool srgb = false;
        bool Valid() const
        {
            return width > 0 && height > 0 && width <= 16384 && height <= 16384 &&
                (channels == 1 || channels == 4) && pixels.size() == size_t(width)*height*channels;
        }
    };
    using VansUITexturePtr = std::shared_ptr<const VansUITexture>;

    struct VansUIVertex
    {
        float x, y, u, v;
        std::uint32_t rgba;
    };

    struct VansUIDrawRange
    {
        VansUITexturePtr texture;
        std::uint32_t first, count;
    };

    // 主线程与渲染线程唯一的界面数据交接点。无文档、脚本、平台或图形设备指针。
    struct VansUIDrawFrame
    {
        std::uint32_t width = 0, height = 0;
        std::vector<VansUIVertex> vertices;
        std::vector<VansUIDrawRange> ranges;
    };
    using VansUIFramePtr = std::shared_ptr<const VansUIDrawFrame>;
    using VansUIFrameList = std::vector<VansUIFramePtr>;
}
