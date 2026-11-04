#pragma once

#include <string>

namespace VansGraphics
{
    struct VansLightCookieSettings
    {
        bool enabled = false;
        std::string textureGuid;
        float strength = 1.0f;
        float sizeX = 10.0f;
        float sizeY = 10.0f;
        float scaleX = 1.0f;
        float scaleY = 1.0f;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float rotationDegrees = 0.0f;
        bool repeat = false;
        bool useAlpha = false;
    };
}
