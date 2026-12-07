#pragma once

namespace VansGraphics
{
class VansTexture;

class IVansTextureViewChangeSink
{
public:
    virtual ~IVansTextureViewChangeSink() = default;
    virtual void OnTextureViewChanged(VansTexture& texture, bool contentChanged) = 0;
};
}
