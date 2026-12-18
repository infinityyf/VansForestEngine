#include "VansScriptContext.h"
#include "VansLuaVectorAccess.h"

#include "../AssetCore/VansAssetGuid.h"
#include "../AudioCore/VansAudioBusSnapshotAsset.h"
#include "../AudioCore/VansAudioDuckingRulesAsset.h"
#include "../AudioCore/VansAudioManager.h"
#include "../AudioCore/VansAudioSystem.h"
#include <type_traits>
#include "../ProjectSystem/VansProjectManager.h"
#include "../RenderCore/VansScene.h"
#include "../Util/VansLog.h"

#include <cmath>
#include <string>
#include <utility>

extern "C"
{
#include <lauxlib.h>
}

namespace
{
using VansRuntime::Detail::ReadVec3;

VansEngine::VansAudioManager* AudioManager()
{
    auto* context = VansScriptContext::GetInstance();
    auto* scene = context ? context->GetScene() : nullptr;
    return scene ? scene->GetAudioManager() : nullptr;
}

void PushLuaAudioBusState(lua_State* L, const VansEngine::AudioBusState& state, float effectiveGain)
{
	lua_newtable(L);
	lua_pushnumber(L, state.gain); lua_setfield(L, -2, "gain");
	lua_pushnumber(L, state.targetGain); lua_setfield(L, -2, "target_gain");
	lua_pushnumber(L, effectiveGain); lua_setfield(L, -2, "effective_gain");
	lua_pushnumber(L, state.lowpassHighFrequencyGain); lua_setfield(L, -2, "lowpass_high_frequency_gain");
	lua_pushnumber(L, state.lowpassHighFrequencyGain); lua_setfield(L, -2, "lowpassHighFrequencyGain");
	lua_pushboolean(L, state.muted); lua_setfield(L, -2, "muted");
	lua_pushboolean(L, state.soloed); lua_setfield(L, -2, "soloed");
	lua_pushboolean(L, VansEngine::IsAudioBusFading(state)); lua_setfield(L, -2, "fading");
}

bool ReadLuaOptionalNumberField(lua_State* L, int tableIndex, const char* field, float& value)
{
	lua_getfield(L, tableIndex, field);
	const bool hasValue = lua_isnumber(L, -1) != 0;
	if (hasValue)
		value = static_cast<float>(lua_tonumber(L, -1));
	lua_pop(L, 1);
	return hasValue;
}

bool ReadLuaOptionalBoolField(lua_State* L, int tableIndex, const char* field, bool& value)
{
	lua_getfield(L, tableIndex, field);
	const bool hasValue = lua_isboolean(L, -1) != 0;
	if (hasValue)
		value = lua_toboolean(L, -1) != 0;
	lua_pop(L, 1);
	return hasValue;
}

std::string ReadLuaOptionalStringField(lua_State* L, int tableIndex, const char* field)
{
	lua_getfield(L, tableIndex, field);
	std::string value;
	if (lua_isstring(L, -1))
		value = lua_tostring(L, -1);
	lua_pop(L, 1);
	return value;
}

bool ReadLuaAudioSnapshotEntry(
	lua_State* L,
	int keyIndex,
	int valueIndex,
	VansEngine::AudioBusSnapshotEntry& entry)
{
	keyIndex = lua_absindex(L, keyIndex);
	valueIndex = lua_absindex(L, valueIndex);

	if (lua_isnumber(L, valueIndex) && lua_type(L, keyIndex) == LUA_TSTRING)
	{
		entry.busName = lua_tostring(L, keyIndex);
		entry.gain = static_cast<float>(lua_tonumber(L, valueIndex));
		return true;
	}

	if (!lua_istable(L, valueIndex))
		return false;

	entry.busName = ReadLuaOptionalStringField(L, valueIndex, "bus");
	if (entry.busName.empty())
		entry.busName = ReadLuaOptionalStringField(L, valueIndex, "name");
	if (entry.busName.empty() && lua_type(L, keyIndex) == LUA_TSTRING)
		entry.busName = lua_tostring(L, keyIndex);
	if (entry.busName.empty())
		return false;

	if (!ReadLuaOptionalNumberField(L, valueIndex, "gain", entry.gain))
	{
		lua_rawgeti(L, valueIndex, 1);
		if (lua_isnumber(L, -1))
			entry.gain = static_cast<float>(lua_tonumber(L, -1));
		lua_pop(L, 1);
	}

	entry.overrideMuted = ReadLuaOptionalBoolField(L, valueIndex, "muted", entry.muted);
	entry.overrideSoloed = ReadLuaOptionalBoolField(L, valueIndex, "soloed", entry.soloed);
	entry.overrideLowpassHighFrequencyGain =
		ReadLuaOptionalNumberField(L, valueIndex, "lowpassHighFrequencyGain", entry.lowpassHighFrequencyGain) ||
		ReadLuaOptionalNumberField(L, valueIndex, "lowpass_high_frequency_gain", entry.lowpassHighFrequencyGain);
	return true;
}

using Mixer = VansEngine::VansAudioManager;

template<typename T, void (Mixer::*Set)(const std::string&, T)>
int SetBus(lua_State* L)
{
	auto* manager = AudioManager();
	if (manager)
	{
		const char* name = luaL_checkstring(L, 1);
		if constexpr (std::is_same_v<T, bool>)
			(manager->*Set)(name, lua_toboolean(L, 2) != 0);
		else
			(manager->*Set)(name, static_cast<float>(luaL_checknumber(L, 2)));
	}
	lua_pushboolean(L, manager != nullptr);
	return 1;
}

int LuaAudioOutputs(lua_State* L)
{
	auto& audio = VansEngine::VansAudioSystem::GetInstance();
	lua_newtable(L);
	int index = 0;
	for (const auto& name : audio.ListOutputs())
	{
		lua_pushlstring(L, name.data(), name.size());
		lua_rawseti(L, -2, ++index);
	}
	lua_pushstring(L, audio.GetActiveDeviceName().c_str());
	return 2;
}

int LuaAudioSelectOutput(lua_State* L)
{
	size_t length;
	const auto* name = luaL_checklstring(L, 1, &length);
	lua_pushboolean(L, AudioManager() && VansEngine::VansAudioSystem::GetInstance().SelectOutput({name, length}));
	return 1;
}

int LuaAudioPlayOneShotAt(lua_State* L)
{
	auto* manager = AudioManager();
	if (!manager)
	{
		lua_pushboolean(L, false);
		lua_pushstring(L, "Audio manager is unavailable");
		return 2;
	}

	const std::string sound = luaL_checkstring(L, 1);
	const glm::vec3 position = ReadVec3(L, 2);
	const float volumeScale = static_cast<float>(luaL_optnumber(L, 3, 1.0));
	const float pitchScale = static_cast<float>(luaL_optnumber(L, 4, 1.0));
	if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
		return luaL_argerror(L, 2, "position must be finite");
	if (!std::isfinite(volumeScale) || volumeScale < 0.0f || volumeScale > 1.0f)
		return luaL_argerror(L, 3, "volume scale must be in [0,1]");
	if (!std::isfinite(pitchScale) || pitchScale < 0.01f || pitchScale > 4.0f)
		return luaL_argerror(L, 4, "pitch scale must be in [0.01,4]");

	const auto handle = manager->PlayAssetOneShot(sound, volumeScale, pitchScale, true,
		position.x, position.y, position.z);
	lua_pushboolean(L, handle.IsValid());
	if (!handle.IsValid())
	{
		const std::string error = manager->Get(sound)
			? "Audio one-shot could not start: " + sound
			: "Audio asset is not loaded: " + sound;
		lua_pushlstring(L, error.data(), error.size());
		return 2;
	}
	return 1;
}

int LuaAudioFadeBusGain(lua_State* L)
{
	auto* manager = AudioManager();
	if (manager)
	{
		manager->FadeBusGain(
			luaL_checkstring(L, 1),
			static_cast<float>(luaL_checknumber(L, 2)),
			static_cast<float>(luaL_optnumber(L, 3, 0.25)));
	}
	lua_pushboolean(L, manager != nullptr);
	return 1;
}

int LuaAudioGetBusState(lua_State* L)
{
	auto* manager = AudioManager();
	if (!manager)
	{
		lua_pushnil(L);
		return 1;
	}

	const std::string busName = luaL_checkstring(L, 1);
	PushLuaAudioBusState(
		L,
		manager->GetBusState(busName),
		manager->GetEffectiveBusGain(busName));
	return 1;
}

int LuaAudioApplySnapshot(lua_State* L)
{
	auto* manager = AudioManager();
	if (!manager)
	{
		lua_pushinteger(L, 0);
		return 1;
	}

	luaL_checktype(L, 1, LUA_TTABLE);
	const int snapshotTable = lua_absindex(L, 1);
	VansEngine::AudioBusSnapshot snapshot;
	snapshot.fadeSeconds = static_cast<float>(luaL_optnumber(L, 2, snapshot.fadeSeconds));
	ReadLuaOptionalNumberField(L, snapshotTable, "fadeSeconds", snapshot.fadeSeconds);
	ReadLuaOptionalNumberField(L, snapshotTable, "fade_seconds", snapshot.fadeSeconds);

	lua_pushnil(L);
	while (lua_next(L, snapshotTable) != 0)
	{
		if (lua_type(L, -2) == LUA_TSTRING)
		{
			const std::string key = lua_tostring(L, -2);
			if (key == "fadeSeconds" || key == "fade_seconds")
			{
				lua_pop(L, 1);
				continue;
			}
		}

		VansEngine::AudioBusSnapshotEntry entry;
		if (ReadLuaAudioSnapshotEntry(L, -2, -1, entry))
			snapshot.buses.push_back(entry);
		lua_pop(L, 1);
	}

	manager->ApplyBusSnapshot(snapshot);
	lua_pushinteger(L, static_cast<lua_Integer>(snapshot.buses.size()));
	return 1;
}

int LuaAudioApplyNamedSnapshot(lua_State* L)
{
	auto* manager = AudioManager();
	const bool applied = manager && manager->ApplyNamedBusSnapshot(luaL_checkstring(L, 1));
	lua_pushboolean(L, applied);
	return 1;
}

int LuaAudioApplySnapshotAsset(lua_State* L)
{
	auto* manager = AudioManager();
	if (!manager)
	{
		lua_pushinteger(L, 0);
		return 1;
	}

	const std::string token = luaL_checkstring(L, 1);
	Vans::VansAssetGuid guid;
	const auto asset = Vans::VansAssetGuid::TryParse(token, guid)
		? Vans::VansProjectManager::Get().GetAssetObjectRepository()
			.ResolveLatest<Vans::VansAudioBusSnapshotAsset>(guid)
		: nullptr;
	if (!asset)
	{
		VANS_LOG_WARN("[LuaAudio] Audio bus snapshot memory asset not found: " << token);
		lua_pushinteger(L, 0);
		return 1;
	}

	VansEngine::AudioBusSnapshot snapshot = asset->snapshot;
	if (lua_isnumber(L, 2))
		snapshot.fadeSeconds = static_cast<float>(lua_tonumber(L, 2));

	manager->ApplyBusSnapshot(snapshot);
	lua_pushinteger(L, static_cast<lua_Integer>(snapshot.buses.size()));
	return 1;
}

bool ReadLuaAudioDuckingRule(lua_State* L, int tableIndex, VansEngine::AudioDuckingRule& rule)
{
	tableIndex = lua_absindex(L, tableIndex);
	rule.triggerBusName = ReadLuaOptionalStringField(L, tableIndex, "trigger");
	if (rule.triggerBusName.empty())
		rule.triggerBusName = ReadLuaOptionalStringField(L, tableIndex, "trigger_bus");
	if (rule.triggerBusName.empty())
		rule.triggerBusName = ReadLuaOptionalStringField(L, tableIndex, "triggerBus");

	rule.targetBusName = ReadLuaOptionalStringField(L, tableIndex, "target");
	if (rule.targetBusName.empty())
		rule.targetBusName = ReadLuaOptionalStringField(L, tableIndex, "target_bus");
	if (rule.targetBusName.empty())
		rule.targetBusName = ReadLuaOptionalStringField(L, tableIndex, "targetBus");

	ReadLuaOptionalNumberField(L, tableIndex, "gain", rule.targetGain);
	ReadLuaOptionalNumberField(L, tableIndex, "target_gain", rule.targetGain);
	ReadLuaOptionalNumberField(L, tableIndex, "targetGain", rule.targetGain);
	ReadLuaOptionalNumberField(L, tableIndex, "attack", rule.attackSeconds);
	ReadLuaOptionalNumberField(L, tableIndex, "attack_seconds", rule.attackSeconds);
	ReadLuaOptionalNumberField(L, tableIndex, "attackSeconds", rule.attackSeconds);
	ReadLuaOptionalNumberField(L, tableIndex, "release", rule.releaseSeconds);
	ReadLuaOptionalNumberField(L, tableIndex, "release_seconds", rule.releaseSeconds);
	ReadLuaOptionalNumberField(L, tableIndex, "releaseSeconds", rule.releaseSeconds);
	ReadLuaOptionalBoolField(L, tableIndex, "enabled", rule.enabled);
	rule.Normalize();
	return !rule.triggerBusName.empty() && !rule.targetBusName.empty();
}

int LuaAudioAddDuckingRule(lua_State* L)
{
	auto* manager = AudioManager();
	if (!manager)
	{
		lua_pushboolean(L, false);
		return 1;
	}

	VansEngine::AudioDuckingRule rule;
	if (lua_istable(L, 1))
	{
		if (!ReadLuaAudioDuckingRule(L, 1, rule))
		{
			lua_pushboolean(L, false);
			return 1;
		}
	}
	else
	{
		rule.triggerBusName = luaL_checkstring(L, 1);
		rule.targetBusName = luaL_checkstring(L, 2);
		rule.targetGain = static_cast<float>(luaL_optnumber(L, 3, rule.targetGain));
		rule.attackSeconds = static_cast<float>(luaL_optnumber(L, 4, rule.attackSeconds));
		rule.releaseSeconds = static_cast<float>(luaL_optnumber(L, 5, rule.releaseSeconds));
		rule.Normalize();
	}

	manager->AddDuckingRule(rule);
	lua_pushboolean(L, true);
	return 1;
}

int LuaAudioClearDuckingRules(lua_State* L)
{
	auto* manager = AudioManager();
	if (manager)
		manager->ClearDuckingRules();
	lua_pushboolean(L, manager != nullptr);
	return 1;
}

int LuaAudioLoadDuckingRulesAsset(lua_State* L)
{
	auto* manager = AudioManager();
	if (!manager)
	{
		lua_pushinteger(L, 0);
		return 1;
	}

	const std::string token = luaL_checkstring(L, 1);
	Vans::VansAssetGuid guid;
	const auto asset = Vans::VansAssetGuid::TryParse(token, guid)
		? Vans::VansProjectManager::Get().GetAssetObjectRepository()
			.ResolveLatest<Vans::VansAudioDuckingRulesAsset>(guid)
		: nullptr;
	if (!asset)
	{
		VANS_LOG_WARN("[LuaAudio] Audio ducking rules memory asset not found: " << token);
		lua_pushinteger(L, 0);
		return 1;
	}

	const bool clearExisting = lua_isboolean(L, 2)
		? (lua_toboolean(L, 2) != 0)
		: true;
	if (clearExisting)
		manager->ClearDuckingRules();
	for (VansEngine::AudioDuckingRule rule : asset->rules)
		manager->AddDuckingRule(std::move(rule));
	lua_pushinteger(L, static_cast<lua_Integer>(asset->rules.size()));
	return 1;
}

}

void VansScriptContext::RegisterLuaAudioBindings()
{
	lua_State* L = m_LuaState;

	const luaL_Reg audioBindings[] = {
		{ "play_one_shot_at", LuaAudioPlayOneShotAt },
		{ "get_output_devices", LuaAudioOutputs },
		{ "set_output_device", LuaAudioSelectOutput },
		{ "set_bus_gain", SetBus<float, &Mixer::SetBusGain> },
		{ "set_bus_lowpass_high_frequency_gain", SetBus<float, &Mixer::SetBusLowpassHighFrequencyGain> },
		{ "fade_bus_gain", LuaAudioFadeBusGain },
		{ "set_bus_muted", SetBus<bool, &Mixer::SetBusMuted> },
		{ "set_bus_soloed", SetBus<bool, &Mixer::SetBusSoloed> },
		{ "get_bus_state", LuaAudioGetBusState },
		{ "apply_snapshot", LuaAudioApplySnapshot },
		{ "apply_named_snapshot", LuaAudioApplyNamedSnapshot },
		{ "apply_snapshot_asset", LuaAudioApplySnapshotAsset },
		{ "add_ducking_rule", LuaAudioAddDuckingRule },
		{ "clear_ducking_rules", LuaAudioClearDuckingRules },
		{ "load_ducking_rules_asset", LuaAudioLoadDuckingRulesAsset },
		{ nullptr, nullptr }
	};
	lua_newtable(L);
	luaL_setfuncs(L, audioBindings, 0);
	lua_setfield(L, -2, "audio");
}
