#include "VansLuaCrowdBridge.h"

#include "VansScriptContext.h"
#include "../RenderCore/VansScene.h"
#include "../SceneRuntime/Crowd/VansCrowdWorld.h"
#include "../AnimationCore/VansCrowdLocomotion.h"
#include "../RenderCore/SceneBuild/VansSceneCrowdRuntime.h"
#include "../Util/VansProfiler.h"

#include <cmath>
#include <limits>
#include <string_view>
#include <new>
#include <utility>

extern "C"
{
#include <lauxlib.h>
}

namespace VansRuntime
{
namespace
{
// 工作区仅归当前Lua状态持有；不缓存场景指针，复用稀疏批次的vector容量。
struct CrowdBatchScratch
{
    std::vector<std::uint32_t> ids;
    std::vector<Vans::VansCrowdMotionCommand> motionCommands;
    std::vector<Vans::VansCrowdMotionReceipt> receipts;
    std::vector<Vans::VansCrowdMotionStatus> motionStatuses;
    std::vector<VansGraphics::VansCrowdPlaybackCommand> playbackCommands;
    std::vector<VansGraphics::VansCrowdPlaybackStatus> playbackStatuses;
    bool busy = false;
};
constexpr const char* ScratchMetatable = "ForestEngine.CrowdBatchScratch";
char ScratchRegistryKey = 0;

int DestroyScratch(lua_State* state)
{
    if (auto* value = static_cast<CrowdBatchScratch*>(luaL_testudata(state, 1, ScratchMetatable)))
    {
        value->~CrowdBatchScratch();
        lua_pushnil(state);
        lua_setmetatable(state, 1);
    }
    return 0;
}

CrowdBatchScratch& Scratch(lua_State* state)
{
    lua_rawgetp(state, LUA_REGISTRYINDEX, &ScratchRegistryKey);
    auto* result = static_cast<CrowdBatchScratch*>(luaL_testudata(state, -1, ScratchMetatable));
    lua_pop(state, 1);
    if (!result)
    {
        result = new (lua_newuserdatauv(state, sizeof(CrowdBatchScratch), 0)) CrowdBatchScratch();
        if (luaL_newmetatable(state, ScratchMetatable))
        {
            lua_pushcfunction(state, DestroyScratch);
            lua_setfield(state, -2, "__gc");
            lua_pushliteral(state, "Crowd batch storage");
            lua_setfield(state, -2, "__metatable");
        }
        lua_setmetatable(state, -2);
        lua_rawsetp(state, LUA_REGISTRYINDEX, &ScratchRegistryKey);
    }
    return *result;
}

struct ScratchScope
{
    explicit ScratchScope(CrowdBatchScratch& scratch) : value(scratch) { value.busy = true; }
    ~ScratchScope() { value.busy = false; }
    ScratchScope(const ScratchScope&) = delete;
    ScratchScope& operator=(const ScratchScope&) = delete;
    CrowdBatchScratch& value;
};

void RawField(lua_State* state, int table, const char* name)
{
    table = lua_absindex(state, table);
    lua_pushstring(state, name);
    lua_rawget(state, table);
}

bool ReadArrayCount(lua_State* state, int index, std::size_t maximum, std::size_t& count)
{
    index = lua_absindex(state, index);
    if (!lua_istable(state, index)) return false;
    count = lua_rawlen(state, index);
    if (!count || count > maximum) return false;
    std::size_t entries = 0;
    lua_pushnil(state);
    while (lua_next(state, index) != 0)
    {
        ++entries;
        const auto key = lua_isinteger(state, -2) ? lua_tointeger(state, -2) : 0;
        const bool valid = entries <= maximum && key > 0 && static_cast<std::uint64_t>(key) <= count;
        lua_pop(state, 1);
        if (!valid)
        {
            lua_pop(state, 1);
            return false;
        }
    }
    return entries == count;
}

int Failure(lua_State* state, const char* error)
{
    lua_pushnil(state);
    lua_pushstring(state, error);
    return 2;
}

bool ReadPositiveField(lua_State* state, int table, const char* name, std::uint64_t& value)
{
    RawField(state, table, name);
    const bool valid = lua_isinteger(state, -1) && lua_tointeger(state, -1) > 0;
    if (valid) value = static_cast<std::uint64_t>(lua_tointeger(state, -1));
    lua_pop(state, 1);
    return valid;
}

bool ReadOptionalNumber(lua_State* state, int table, const char* name, float& value)
{
    RawField(state, table, name);
    const bool omitted = lua_isnil(state, -1);
    const double number = omitted ? 0.0 : lua_tonumber(state, -1);
    const bool valid = omitted || (lua_type(state, -1) == LUA_TNUMBER && std::isfinite(number) &&
        std::abs(number) <= (std::numeric_limits<float>::max)());
    if (valid && !omitted) value = static_cast<float>(number);
    lua_pop(state, 1);
    return valid;
}

bool ReadIds(lua_State* state, std::vector<std::uint32_t>& ids)
{
    ids.clear();
    std::size_t count = 0;
    if (!ReadArrayCount(state, 1, Vans::MaximumCrowdMotionBatch, count)) return false;
    ids.reserve(count);
    for (std::size_t i = 1; i <= count; ++i)
    {
        lua_rawgeti(state, 1, static_cast<lua_Integer>(i));
        const auto value = lua_isinteger(state, -1) ? lua_tointeger(state, -1) : 0;
        lua_pop(state, 1);
        if (value <= 0 || static_cast<std::uint64_t>(value) > UINT32_MAX) return false;
        ids.push_back(static_cast<std::uint32_t>(value));
    }
    return true;
}

void IntegerField(lua_State* state, const char* name, std::uint64_t value)
{ lua_pushinteger(state, static_cast<lua_Integer>(value)); lua_setfield(state, -2, name); }
void NumberField(lua_State* state, const char* name, double value)
{ lua_pushnumber(state, value); lua_setfield(state, -2, name); }
void BooleanField(lua_State* state, const char* name, bool value)
{ lua_pushboolean(state, value); lua_setfield(state, -2, name); }
void StringField(lua_State* state, const char* name, const char* value)
{ lua_pushstring(state, value); lua_setfield(state, -2, name); }

const char* MotionStateName(Vans::VansCrowdMotionRequestState value)
{
    using State = Vans::VansCrowdMotionRequestState;
    switch (value)
    {
    case State::Roaming: return "roaming";
    case State::Moving: return "moving";
    case State::Arrived: return "arrived";
    case State::Holding: return "holding";
    case State::Blocked: return "blocked";
    case State::Cancelled: return "cancelled";
    }
    return "unknown";
}

const char* ReceiptName(Vans::VansCrowdMotionCommandResult value)
{
    using Result = Vans::VansCrowdMotionCommandResult;
    switch (value)
    {
    case Result::Accepted: return "accepted";
    case Result::InvalidPopulation: return "invalid_population";
    case Result::InvalidResident: return "invalid_resident";
    case Result::StaleSequence: return "stale_sequence";
    case Result::InvalidCommand: return "invalid_command";
    case Result::IndependentlyControlled: return "independently_controlled";
    case Result::Unreachable: return "unreachable";
    }
    return "unknown";
}

const char* PlaybackStateName(VansGraphics::VansCrowdPlaybackState value)
{
    using State = VansGraphics::VansCrowdPlaybackState;
    switch (value)
    {
    case State::Locomotion: return "locomotion";
    case State::Playing: return "playing";
    case State::Completed: return "completed";
    case State::Stopped: return "stopped";
    case State::Paused: return "paused";
    }
    return "unknown";
}

VansGraphics::VansScene* GetScene()
{
    const auto* context = VansScriptContext::GetInstance();
    return context ? context->GetScene() : nullptr;
}

bool ReadNumber(lua_State* state, int index, float& result)
{
    if (lua_type(state, index) != LUA_TNUMBER)
        return false;
    const double value = lua_tonumber(state, index);
    if (!std::isfinite(value) || std::abs(value) > (std::numeric_limits<float>::max)())
        return false;
    result = static_cast<float>(value);
    return true;
}

bool ReadPosition(lua_State* state, int first, glm::vec3& position)
{
    return ReadNumber(state, first, position.x) && ReadNumber(state, first+1, position.y) &&
        ReadNumber(state, first+2, position.z);
}

std::uint32_t ReadResidentId(lua_State* state, int index)
{
    if (!lua_isinteger(state, index))
        return 0;
    const auto id = lua_tointeger(state, index);
    return id>0 && static_cast<std::uint64_t>(id)<=(std::numeric_limits<std::uint32_t>::max)()
        ? static_cast<std::uint32_t>(id) : 0;
}

int FindNearest(lua_State* state)
{
    auto* scene = GetScene();
    const bool details = lua_isboolean(state, 5) && lua_toboolean(state, 5) != 0;
    Vans::VansCrowdProximity proximity;
    glm::vec3 origin;
    float range;
    const auto id = scene && ReadPosition(state, 1, origin) && ReadNumber(state, 4, range)
        ? scene->FindCrowdResident(origin, range, details ? &proximity : nullptr) : 0;
    if (id) lua_pushinteger(state, id);
    else lua_pushnil(state);
    if (!details) return 1;
    lua_pushnumber(state, proximity.residentDistance);
    lua_pushnumber(state, proximity.routeDistance);
    lua_pushnumber(state, proximity.maximumSpeed);
    return 4;
}

int FindNearby(lua_State* state)
{
    const auto* scene = GetScene();
    glm::vec3 origin;
    float range;
    const lua_Integer limit = luaL_optinteger(state, 5, 16);
    luaL_argcheck(state, limit >= 1 && limit <= 64, 5, "expected a limit between 1 and 64");
    std::vector<std::uint32_t> ids;
    if (scene && ReadPosition(state, 1, origin) && ReadNumber(state, 4, range))
        scene->FindNearbyCrowdResidents(origin, range, static_cast<std::size_t>(limit), ids);
    lua_createtable(state, static_cast<int>(ids.size()), 0);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        lua_pushinteger(state, ids[i]);
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int GetMotionState(lua_State* state)
{
    const auto* scene = GetScene();
    const auto motion = scene ? scene->GetCrowdMotionState() : Vans::VansCrowdMotionState{};
    lua_pushnumber(state, motion.simulationSeconds);
    lua_pushinteger(state, static_cast<lua_Integer>(motion.controlRevision));
    return 2;
}

int GetPopulation(lua_State* state)
{
    const auto* scene = GetScene();
    const auto motion = scene ? scene->GetCrowdMotionState() : Vans::VansCrowdMotionState{};
    lua_pushinteger(state, static_cast<lua_Integer>(motion.generation));
    lua_pushinteger(state, scene ? scene->GetCrowdCount() : 0);
    return 2;
}

int GetDiagnostics(lua_State* state)
{
    const auto* scene = GetScene();
    if (!scene) return Failure(state, "Crowd diagnostics require an active scene.");
    const auto value = scene->GetCrowdStatistics();
    lua_createtable(state, 0, 14);
    IntegerField(state, "resident_count", value.residentCount);
    IntegerField(state, "independent_count", value.independentCount);
    IntegerField(state, "representation_count", value.representationCount);
    IntegerField(state, "active_representation_count", value.activeRepresentationCount);
    IntegerField(state, "animation_count", value.animationCount);
    IntegerField(state, "resident_state_bytes_per_agent", value.residentStateBytesPerAgent);
    IntegerField(state, "agent_capacity_bytes", value.agentCapacityBytes);
    IntegerField(state, "request_capacity_bytes", value.requestCapacityBytes);
    IntegerField(state, "motion_capacity_bytes", value.motionCapacityBytes);
    IntegerField(state, "path_capacity_bytes", value.pathCapacityBytes);
    IntegerField(state, "player_state_bytes_per_agent", value.playerStateBytesPerAgent);
    IntegerField(state, "player_capacity_bytes", value.playerCapacityBytes);
    IntegerField(state, "baked_matrix_bytes", value.bakedMatrixBytes);
    return 1;
}

int SubmitMotion(lua_State* state)
{
    VANS_PROFILE_SCOPE("Crowd::ScriptSubmitMotion", Vans::ProfileCategory::Script);
    auto* scene = GetScene();
    if (!scene || !lua_istable(state, 1)) return Failure(state, "Expected a runtime scene and a command array.");
    auto& scratch = Scratch(state);
    if (scratch.busy) return Failure(state, "Reentrant Crowd batch access is not allowed.");
    ScratchScope scope(scratch);
    scratch.motionCommands.clear();
    std::size_t count = 0;
    if (!ReadArrayCount(state, 1, Vans::MaximumCrowdMotionBatch, count))
        return Failure(state, "Motion batch must be a dense array of 1..256 commands.");
    scratch.motionCommands.reserve(count);
    for (std::size_t i = 1; i <= count; ++i)
    {
        lua_rawgeti(state, 1, static_cast<lua_Integer>(i));
        const int row = lua_gettop(state);
        Vans::VansCrowdMotionCommand command;
        std::uint64_t id = 0;
        bool valid = lua_istable(state, row) && ReadPositiveField(state, row, "generation", command.generation) &&
            ReadPositiveField(state, row, "sequence", command.sequence) && ReadPositiveField(state, row, "id", id) && id <= UINT32_MAX;
        command.id = static_cast<std::uint32_t>(id);
        if (valid)
        {
            RawField(state, row, "kind");
            std::size_t length = 0;
            const char* text = lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &length) : nullptr;
            const std::string_view kind = text ? std::string_view{text, length} : std::string_view{};
            if (kind == "move_to") command.kind = Vans::VansCrowdMotionCommandKind::MoveTo;
            else if (kind == "hold") command.kind = Vans::VansCrowdMotionCommandKind::Hold;
            else if (kind == "roam") command.kind = Vans::VansCrowdMotionCommandKind::Roam;
            else if (kind == "cancel") command.kind = Vans::VansCrowdMotionCommandKind::Cancel;
            else valid = false;
            lua_pop(state, 1);
        }
        if (valid && command.kind == Vans::VansCrowdMotionCommandKind::MoveTo)
        {
            RawField(state, row, "target");
            valid = lua_istable(state, -1);
            if (valid)
            {
                const int target = lua_gettop(state);
                for (int axis = 0; axis < 3 && valid; ++axis)
                {
                    RawField(state, target, axis == 0 ? "x" : axis == 1 ? "y" : "z");
                    valid = ReadNumber(state, -1, command.target[axis]);
                    lua_pop(state, 1);
                }
            }
            lua_pop(state, 1);
        }
        valid = valid && ReadOptionalNumber(state, row, "speed", command.speed) &&
            ReadOptionalNumber(state, row, "heading_radians", command.heading);
        lua_pop(state, 1);
        if (!valid) return Failure(state, "Invalid motion command identity, kind, target or numeric value.");
        scratch.motionCommands.push_back(command);
    }
    std::string error;
    if (!scene->SubmitCrowdMotionCommands(scratch.motionCommands, scratch.receipts, error)) return Failure(state, error.c_str());
    lua_createtable(state, static_cast<int>(scratch.receipts.size()), 0);
    for (std::size_t i = 0; i < scratch.receipts.size(); ++i)
    {
        const auto& receipt = scratch.receipts[i];
        lua_createtable(state, 0, 3);
        IntegerField(state, "id", receipt.id); IntegerField(state, "sequence", receipt.sequence);
        StringField(state, "result", ReceiptName(receipt.result));
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int ReadMotion(lua_State* state)
{
    VANS_PROFILE_SCOPE("Crowd::ScriptReadMotion", Vans::ProfileCategory::Script);
    const auto* scene = GetScene();
    if (!scene) return Failure(state, "Expected a runtime scene and 1..256 resident IDs.");
    auto& scratch = Scratch(state);
    if (scratch.busy) return Failure(state, "Reentrant Crowd batch access is not allowed.");
    ScratchScope scope(scratch);
    if (!ReadIds(state, scratch.ids)) return Failure(state, "Expected a dense array of 1..256 resident IDs.");
    std::string error;
    if (!scene->ReadCrowdMotionStatuses(scratch.ids, scratch.motionStatuses, error)) return Failure(state, error.c_str());
    lua_createtable(state, static_cast<int>(scratch.motionStatuses.size()), 0);
    for (std::size_t i = 0; i < scratch.motionStatuses.size(); ++i)
    {
        const auto& value = scratch.motionStatuses[i];
        lua_createtable(state, 0, 15);
        IntegerField(state, "generation", value.generation); IntegerField(state, "id", value.id);
        IntegerField(state, "sequence", value.sequence); StringField(state, "state", MotionStateName(value.state));
        BooleanField(state, "controlled", value.independentlyControlled); BooleanField(state, "active", value.active);
        NumberField(state, "x", value.motion.position.x); NumberField(state, "y", value.motion.position.y);
        NumberField(state, "z", value.motion.position.z); NumberField(state, "heading_radians", value.motion.heading);
        NumberField(state, "speed_meters_per_second", value.motion.speed);
        NumberField(state, "distance_meters", value.motion.distance); NumberField(state, "active_seconds", value.motion.activeSeconds);
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int SubmitPlayback(lua_State* state)
{
    VANS_PROFILE_SCOPE("Crowd::ScriptSubmitPlayback", Vans::ProfileCategory::Script);
    auto* scene = GetScene();
    if (!scene || !lua_istable(state, 1)) return Failure(state, "Expected a runtime scene and a playback command array.");
    auto& scratch = Scratch(state);
    if (scratch.busy) return Failure(state, "Reentrant Crowd batch access is not allowed.");
    ScratchScope scope(scratch);
    scratch.playbackCommands.clear();
    std::size_t count = 0;
    if (!ReadArrayCount(state, 1, VansGraphics::MaximumCrowdPlaybackBatch, count))
        return Failure(state, "Playback batch must be a dense array of 1..256 commands.");
    scratch.playbackCommands.reserve(count);
    for (std::size_t i = 1; i <= count; ++i)
    {
        lua_rawgeti(state, 1, static_cast<lua_Integer>(i));
        const int row = lua_gettop(state);
        VansGraphics::VansCrowdPlaybackCommand command;
        std::uint64_t id = 0;
        bool valid = lua_istable(state, row) && ReadPositiveField(state, row, "generation", command.generation) &&
            ReadPositiveField(state, row, "sequence", command.sequence) && ReadPositiveField(state, row, "id", id) && id <= UINT32_MAX;
        command.id = static_cast<std::uint32_t>(id);
        if (valid)
        {
            RawField(state, row, "stop");
            valid = lua_isnil(state, -1) || lua_isboolean(state, -1);
            command.stop = lua_toboolean(state, -1) != 0;
            lua_pop(state, 1);
            RawField(state, row, "animation");
            if (command.stop)
                valid = valid && lua_isnil(state, -1);
            else
            {
                std::size_t length = 0;
                const char* name = lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &length) : nullptr;
                valid = valid && name && length > 0 && length <= 64;
                if (valid) command.animation.assign(name, length);
            }
            lua_pop(state, 1);
        }
        valid = valid && ReadOptionalNumber(state, row, "blend_seconds", command.blendSeconds) &&
            ReadOptionalNumber(state, row, "play_rate", command.playRate);
        lua_pop(state, 1);
        if (!valid) return Failure(state, "Invalid playback command identity, animation or numeric value.");
        scratch.playbackCommands.push_back(std::move(command));
    }
    std::string error;
    if (!scene->SubmitCrowdPlaybackCommands(scratch.playbackCommands, error)) return Failure(state, error.c_str());
    lua_pushboolean(state, true);
    return 1;
}

int ReadPlayback(lua_State* state)
{
    VANS_PROFILE_SCOPE("Crowd::ScriptReadPlayback", Vans::ProfileCategory::Script);
    const auto* scene = GetScene();
    if (!scene) return Failure(state, "Expected a runtime scene and 1..256 resident IDs.");
    auto& scratch = Scratch(state);
    if (scratch.busy) return Failure(state, "Reentrant Crowd batch access is not allowed.");
    ScratchScope scope(scratch);
    if (!ReadIds(state, scratch.ids)) return Failure(state, "Expected a dense array of 1..256 resident IDs.");
    std::string error;
    if (!scene->ReadCrowdPlaybackStatuses(scratch.ids, scratch.playbackStatuses, error)) return Failure(state, error.c_str());
    lua_createtable(state, static_cast<int>(scratch.playbackStatuses.size()), 0);
    for (std::size_t i = 0; i < scratch.playbackStatuses.size(); ++i)
    {
        const auto& value = scratch.playbackStatuses[i];
        lua_createtable(state, 0, 8);
        IntegerField(state, "generation", value.generation); IntegerField(state, "id", value.id);
        IntegerField(state, "sequence", value.sequence); StringField(state, "state", PlaybackStateName(value.state));
        lua_pushlstring(state, value.animation.data(), value.animation.size()); lua_setfield(state, -2, "animation");
        NumberField(state, "normalized_time", value.normalizedTime); BooleanField(state, "loop", value.loop);
        lua_rawseti(state, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int BeginInteraction(lua_State* state)
{
    auto* scene = GetScene();
    Vans::VansCrowdControlLease lease;
    std::string error = "Expected an active scene and a crowd resident ID.";
    const auto id = ReadResidentId(state, 1);
    if (!scene || !id || !scene->BeginCrowdInteraction(id, lease, error))
    {
        lua_pushnil(state);
        lua_pushlstring(state, error.data(), error.size());
        return 2;
    }
    lua_createtable(state, 0, 7);
    lua_pushinteger(state, lease.motion.id); lua_setfield(state, -2, "id");
    lua_pushinteger(state, static_cast<lua_Integer>(lease.token)); lua_setfield(state, -2, "token");
    lua_pushnumber(state, lease.motion.position.x); lua_setfield(state, -2, "x");
    lua_pushnumber(state, lease.motion.position.y); lua_setfield(state, -2, "y");
    lua_pushnumber(state, lease.motion.position.z); lua_setfield(state, -2, "z");
    lua_pushnumber(state, lease.motion.heading); lua_setfield(state, -2, "heading_radians");
    lua_pushnumber(state, lease.motion.speed); lua_setfield(state, -2, "speed_meters_per_second");
    std::uint32_t materialSet = 0;
    const auto representation = scene->GetCrowdRepresentation(id, materialSet);
    lua_pushlstring(state, representation.data(), representation.size()); lua_setfield(state, -2, "representation");
    lua_pushinteger(state, materialSet + 1); lua_setfield(state, -2, "material_set");
    return 1;
}

int GetRepresentation(lua_State* state)
{
    const auto* scene = GetScene();
    std::uint32_t materialSet = 0;
    const auto representation = scene ? scene->GetCrowdRepresentation(ReadResidentId(state, 1), materialSet)
        : std::string_view{};
    if (representation.empty())
    {
        lua_pushnil(state);
        return 1;
    }
    lua_pushlstring(state, representation.data(), representation.size());
    lua_pushinteger(state, materialSet + 1);
    return 2;
}

int EndInteraction(lua_State* state)
{
    VANS_PROFILE_SCOPE("Crowd::EndInteraction", Vans::ProfileCategory::Script);
    auto* scene = GetScene();
    const auto id = ReadResidentId(state, 1);
    const auto token = lua_isinteger(state, 2) ? lua_tointeger(state, 2) : 0;
    glm::vec3 position;
    float heading;
    std::string error = "Expected a crowd resident ID, control token and return pose.";
    const bool returned = scene && id && token>0 && ReadPosition(state, 3, position) &&
        ReadNumber(state, 6, heading) &&
        scene->EndCrowdInteraction(id, static_cast<std::uint64_t>(token), position, heading, error);
    lua_pushboolean(state, returned);
    lua_pushlstring(state, error.data(), error.size());
    return 2;
}
}

void VansLuaCrowdBridge::Register(lua_State* state)
{
    const luaL_Reg bindings[]{
        {"find_nearest", FindNearest},
        {"find_nearby", FindNearby},
        {"get_motion_state", GetMotionState},
        {"get_population", GetPopulation},
        {"get_diagnostics", GetDiagnostics},
        {"submit_motion", SubmitMotion},
        {"read_motion", ReadMotion},
        {"submit_playback", SubmitPlayback},
        {"read_playback", ReadPlayback},
        {"get_representation", GetRepresentation},
        {"begin_interaction", BeginInteraction},
        {"end_interaction", EndInteraction},
        {nullptr, nullptr}};
    lua_newtable(state);
    luaL_setfuncs(state, bindings, 0);
    lua_setfield(state, -2, "crowd");
}
}
