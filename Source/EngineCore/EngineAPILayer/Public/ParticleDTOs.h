#pragma once

#include "EditorMathDTOs.h"
#include "../../AssetCore/Serialization/VansSerializedValue.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Vans::EditorAPI
{
    struct ParticleRibbonPointSnapshot
    {
        Vec3 position;
        float width = 0, alpha = 0, u = 0;
        std::uint64_t sequence = 0;
    };
    struct ParticleRibbonSnapshot
    {
        std::uint64_t id = 0;
        bool hasSourceRoot = false;
        std::vector<ParticleRibbonPointSnapshot> points;
    };
    struct ParticleAuthoringField
    {
        std::string pathPattern;
        std::vector<std::string> choices;
        bool hasLimits = false;
        double minimum = 0, maximum = 0, step = 0.01;
        bool textureReference = false;
    };

    struct ParticleAuthoringSchemaSnapshot
    {
        std::vector<ParticleAuthoringField> fields;
        Vans::VansSerializedValue defaults;
    };

	struct ParticleDebugEmitter
	{
		std::uint32_t instanceIndex = 0, instanceGeneration = 0, emitterIndex = 0;
		std::string effectName, emitterName;
		std::vector<ParticleRibbonSnapshot> ribbons;
	};
	struct ParticleDebugSnapshot
	{
        std::uint64_t uploadBytes=0,allocatedBytes=0,birthUploadBytes=0;
        std::uint32_t poolSlots=0,sortedPoints=0,indirectDraws=0,programPoints=0;
        std::uint32_t drawCount=0,droppedDraws=0,gpuPoints=0,gpuBatches=0,cpuExpandedPoints=0,unsupportedOutputs=0;
        double prepareUs=0,gpuBatchUs=-1;
        bool usesProbeLighting=false;
		bool available = false, truncated = false;
		std::uint64_t sceneGeneration = 0, totalPoints = 0, capturedPoints = 0, totalEmitters = 0;
		std::vector<ParticleDebugEmitter> emitters;
	};

}
