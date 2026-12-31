#pragma once
#include <string_view>

struct ImGuiTextFilter;
namespace Vans { struct VansSerializedValue; }
namespace Vans::EditorAPI { struct ParticleAuthoringSchemaSnapshot; }

namespace VansGraphics::InspectorControls
{
enum class ParticleStage { All, Spawn, Initialize, Update, Output };
ParticleStage DrawParticleStages(const Vans::VansSerializedValue& emitter);
bool ParticleStageContains(ParticleStage stage, std::string_view field);
bool ParticleOutputFieldVisible(const Vans::VansSerializedValue& output, std::string_view field);
bool ParticleCurveFieldVisible(const Vans::VansSerializedValue& curve, std::string_view field);
void SeedParticleCurve(Vans::VansSerializedValue& curve);
int InsertParticleKey(Vans::VansSerializedValue& track, bool gradient, float time, float limit);
bool DrawParticleTrack(Vans::VansSerializedValue& track, bool gradient, float limit, bool signedValue);
bool DrawParticleModuleAddMenu(Vans::VansSerializedValue& stack, std::string_view phase,
    const Vans::EditorAPI::ParticleAuthoringSchemaSnapshot& schema, ImGuiTextFilter& filter);
void DrawParticleOutputSummary(const Vans::VansSerializedValue& renderer);
}
