#pragma once

#include "../Public/GAFEditorDTOs.h"

namespace Vans::EditorAPI
{
class GameplayActionSimulationBridge
{
public:
	static GAFSimulationResult Simulate(const GAFSimulationRequest& request);
};
}
