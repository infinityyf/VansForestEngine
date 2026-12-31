#pragma once

#include "ParticleDTOs.h"
#include <memory>

namespace Vans::EditorAPI
{
    struct ParticlePreviewPoint
    {
        Vec3 position;
        float size = 0;
        float r = 1, g = 1, b = 1, a = 1;
    };

    struct ParticleEmitterPreview
    {
        std::string name, backendHint;
        uint32_t nodeId=0, alive=0, capacity=0, outputs=0, sorted=0;
        bool gpu=false;
    };
    struct ParticlePreviewSnapshot
    {
        std::uint64_t revision = 0, capacity = 0;
        std::uint32_t alive = 0, outputs = 0, bindings = 0, expressions = 0;
        float seconds = 0, duration = 0;
        double compileMs = 0, simulationMs = 0;
        std::uint32_t reusedEmitters = 0;
        bool pending = false, finished = false, continued = false;
        std::vector<ParticleEmitterPreview> emitters;
        std::vector<ParticlePreviewPoint> points;
        std::vector<std::string> events;
    };

    struct ParticlePreviewMaterial
    {
        static constexpr int Resolution=96;
        int outputs=0,frames=1;
        bool sixWay=false;
        std::string name,message;
        std::vector<std::uint32_t> rgba;
    };
    enum class ParticlePreviewAction { Hold, Advance, Restart, Seek };

    class IParticlePreviewSession
    {
    public:
        virtual ~IParticlePreviewSession() = default;
        virtual bool Compile(const VansSerializedValue& document, std::string& error, std::uint32_t soloEmitter = 0) = 0;
        virtual const ParticlePreviewMaterial& Material(int output,int frame,Vec3 light,Vec3 tint)=0;
        virtual bool SendEvent(const std::string& name, std::string& error) = 0;
        virtual bool Tick(ParticlePreviewAction action, float seconds, std::string& error) = 0;
        virtual const ParticlePreviewSnapshot& Snapshot() const = 0;
    };

	class IParticleEditorAPI
	{
	public:
		virtual ~IParticleEditorAPI() = default;
		virtual ParticleAuthoringSchemaSnapshot GetParticleAuthoringSchema() const = 0;
		virtual std::unique_ptr<IParticlePreviewSession> CreateParticlePreview() const = 0;
		virtual ParticleDebugSnapshot GetParticleDebugSnapshot() const = 0;
        virtual bool SetParticleScenePreview(IParticlePreviewSession& preview, bool enabled, Vec3 position,
            bool solo, std::string& error) = 0;
        virtual void SetParticleLightingView(std::uint32_t view)=0;
	};
}
