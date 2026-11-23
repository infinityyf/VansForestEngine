#include "VansLuaCrowdBridge.h"

#include "VansScriptContext.h"
#include "../RenderCore/VansScene.h"
#include "../SceneRuntime/Crowd/VansCrowdWorld.h"
#include "../Util/VansProfiler.h"

#include <cmath>
#include <limits>

extern "C"
{
#include <lauxlib.h>
}

namespace VansRuntime
{
namespace
{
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
        {"get_representation", GetRepresentation},
        {"begin_interaction", BeginInteraction},
        {"end_interaction", EndInteraction},
        {nullptr, nullptr}};
    lua_newtable(state);
    luaL_setfuncs(state, bindings, 0);
    lua_setfield(state, -2, "crowd");
}
}
