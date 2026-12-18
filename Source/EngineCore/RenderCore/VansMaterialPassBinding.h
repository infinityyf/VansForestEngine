#pragma once

namespace VansGraphics
{
    // Stable pass names shared by program declarations, materials and draw preparation.
    namespace VansPass
    {
        inline constexpr const char* GBUFFER = "gbuffer";
        inline constexpr const char* SHADOW = "shadow";
        inline constexpr const char* PUNCTUAL_SHADOW = "punctualShadow";
        inline constexpr const char* FORWARD_OPAQUE_PRE_ATMOSPHERE = "forwardOpaquePreAtmosphere";
        inline constexpr const char* FORWARD_TRANSPARENT = "transparent";
        inline constexpr const char* TRANSPARENCY_CAPTURE = "transparencyCapture";
        inline constexpr const char* HAIR_QUERY_CAPTURE = "hairQueryCapture";
        inline constexpr const char* HAIR_QUERY_CAPTURE_SKY = "hairQueryCaptureSky";
        inline constexpr const char* DEFERRED = "deferred";
        inline constexpr const char* THIN = "deferredThin";
        inline constexpr const char* PROBE_VIEW = "deferredProbe";
        inline constexpr const char* POST_PROCESS = "postProcess";
        inline constexpr const char* HAIR_VISIBILITY = "hairVisibility";
        inline constexpr const char* HAIR_LIGHTING = "hairLighting";
        inline constexpr const char* HAIR_LIGHTING_SKY = "hairLightingSky";
        inline constexpr const char* HAIR_LIGHTING_MEDIA = "hairLightingMedia";
        inline constexpr const char* HAIR_LIGHTING_MEDIA_SKY = "hairLightingMediaSky";
        inline constexpr const char* HAIR_COMPOSITE = "hairComposite";
        inline constexpr const char* VELOCITY = "velocity";
        inline constexpr const char* PRE_DEPTH = "preDepth";
        inline constexpr const char* DECAL_MODIFIER = "decalModifier";
        inline constexpr const char* ROAD_DECAL_MODIFIER = "roadDecalModifier";
        inline constexpr const char* SPLINE_DECAL_MODIFIER = "splineDecalModifier";
    }

    class VansGraphicsShader;

    // Shader-owned immutable proof. Materials and frozen frames borrow it through
    // the same scene epoch/idle retirement that protects the shader resource.
    struct VansMaterialPassBinding final
    {
        VansGraphicsShader* shader=nullptr;
        bool builtinStaticShadow=false;
        bool instancedDrawEligible=false;
        bool builtinShadowPosition=false;
    };
}
