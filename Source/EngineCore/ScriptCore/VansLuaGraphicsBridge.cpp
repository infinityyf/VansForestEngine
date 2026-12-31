#include "VansLuaGraphicsBridge.h"
#include "VansScriptContext.h"
#include "../RenderCore/VansScene.h"
#include "../RenderCore/VulkanCore/VansGpuCommands.h"
#include "../RenderCore/SceneBuild/VansSceneMaterialBuilder.h"
#include "../AssetCore/Serialization/VansSerializedValueAccess.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
extern "C"
{
#include <lauxlib.h>
}

namespace VansRuntime
{
namespace
{
using namespace VansGraphics;
using Kernel = std::shared_ptr<VansComputeInstance>;
constexpr auto ResourceMeta = "Forest.GpuResource";
constexpr auto KernelMeta = "Forest.Compute";
constexpr auto TicketMeta = "Forest.GpuTicket";

VansScene* Scene(lua_State* L)
{
    auto* context = VansScriptContext::GetInstance();
    return context && context->GetLuaState() == L ? context->GetScene() : nullptr;
}
int Reject(lua_State* L, const std::string& error)
{
    lua_pushnil(L);
    lua_pushlstring(L, error.data(), error.size());
    return 2;
}
int Accepted(lua_State* L, bool ok, const std::string& error)
{
    if (!ok) return Reject(L, error);
    lua_pushboolean(L, 1);
    return 1;
}
template<class T> int Release(lua_State* L)
{
    static_cast<T*>(lua_touserdata(L, 1))->~T();
    return 0;
}
template<class T> int Push(lua_State* L, const char* type, T value)
{
    new (lua_newuserdata(L, sizeof(T))) T(std::move(value));
    luaL_setmetatable(L, type);
    return 1;
}
template<class T> void Register(lua_State* L, const char* type, const luaL_Reg* methods)
{
    luaL_newmetatable(L, type);
    lua_pushcfunction(L, Release<T>);
    lua_setfield(L, -2, "__gc");
    lua_pushboolean(L, false);
    lua_setfield(L, -2, "__metatable");
    lua_newtable(L);
    if (methods) luaL_setfuncs(L, methods, 0);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
}
std::string Text(lua_State* L, int i)
{
    if (lua_type(L, i) != LUA_TSTRING) return {};
    size_t size = 0;
    auto* s = lua_tolstring(L, i, &size);
    return size <= 256 && !std::memchr(s, 0, size) ? std::string(s, size) : std::string{};
}
std::string StringField(lua_State* L, int i, const char* key)
{
    lua_getfield(L, i, key);
    auto result = Text(L, -1);
    lua_pop(L, 1);
    return result;
}
std::string Guid(lua_State* L, int i)
{
    return lua_istable(L, i) ? StringField(L, i, "guid") : Text(L, i);
}
bool UInt(lua_State* L, int i, unsigned& value)
{
    if (!lua_isinteger(L, i)) return false;
    const auto v = lua_tointeger(L, i);
    if (v < 0 || v > UINT32_MAX) return false;
    value = static_cast<unsigned>(v);
    return true;
}
bool OptionalUInt(lua_State* L, int i, const char* key, unsigned& value)
{
    lua_getfield(L, i, key);
    const bool ok = lua_isnil(L, -1) || UInt(L, -1, value);
    lua_pop(L, 1);
    return ok;
}
bool Flag(lua_State* L, int i, const char* key, bool& value)
{
    lua_getfield(L, i, key);
    const bool ok = lua_isnil(L, -1) || lua_isboolean(L, -1);
    if (lua_isboolean(L, -1)) value = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return ok;
}
int CreateResource(lua_State* L, bool texture)
{
    auto* scene = Scene(L);
    const int options = texture ? 4 : 2;
    VansGpuResourceDesc desc;
    desc.storage = !texture;
    if (!scene || !lua_istable(L, options) ||
        !Flag(L, options, "storage", desc.storage) || !Flag(L, options, "sampled", desc.sampled) ||
        !Flag(L, options, "readback", desc.readback)) return Reject(L, "Expected resource usage flags");
    if (texture)
    {
        if (!UInt(L, 1, desc.width) || !UInt(L, 2, desc.height)) return Reject(L, "Invalid width or height");
        desc.format = Text(L, 3);
        desc.semantic = StringField(L, options, "semantic");
    }
    else if (!UInt(L, 1, desc.bytes) || !desc.bytes) return Reject(L, "Invalid buffer size");
    std::string error;
    auto resource = scene->GpuCommands().Create(desc, error);
    return resource ? Push(L, ResourceMeta, resource) : Reject(L, error);
}
int OpenOutput(lua_State* L)
{
    auto* scene = Scene(L);
    if (!scene || Text(L, 1).empty()) return Reject(L, "Expected output resource key");
    std::string error;
    auto resource = scene->GpuCommands().OpenOutput(Text(L, 1), error);
    return resource ? Push(L, ResourceMeta, resource) : Reject(L, error);
}
int CreateKernel(lua_State* L)
{
    auto* scene = Scene(L);
    if (!scene || (!lua_isnoneornil(L, 2) && Text(L, 2).empty())) return Reject(L, "Expected compute asset and optional kernel");
    std::string error;
    auto kernel = scene->GpuCommands().CreateInstance(Guid(L, 1), Text(L, 2), error);
    return kernel ? Push(L, KernelMeta, kernel) : Reject(L, error);
}
VansComputeInstance* Instance(lua_State* L)
{
    auto* ptr = static_cast<Kernel*>(luaL_testudata(L, 1, KernelMeta));
    return ptr ? ptr->get() : nullptr;
}
int SetValue(lua_State* L, const char* type)
{
    auto* k = Instance(L);
    if (!k) return Reject(L, "Expected compute instance");
    std::vector<double> values;
    if (lua_istable(L, 3))
    {
        const auto count = lua_rawlen(L, 3);
        if (count > 65536) return Reject(L, "Uniform array too long");
        for (size_t i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, 3, i);
            if (lua_type(L, -1) != LUA_TNUMBER) return Reject(L, "Expected numeric array");
            values.push_back(lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
    }
    else if (lua_type(L, 3) == LUA_TNUMBER) values.push_back(lua_tonumber(L, 3));
    else return Reject(L, "Expected numeric kernel value");
    std::string error;
    return Accepted(L, k->Set(Text(L, 2), type, values, error), error);
}
int BindResource(lua_State* L, bool texture)
{
    auto* k = Instance(L);
    auto* r = static_cast<VansGpuHandle*>(luaL_testudata(L, 3, ResourceMeta));
    const auto name = Text(L, 2);
    if (!k || !r) return Reject(L, "Expected kernel and GPU resource");
    for (const auto& field : k->Fields())
        if (field.name == name && (field.type == "buffer") == texture) return Reject(L, "Wrong kernel resource type");
    std::string error;
    return Accepted(L, k->Bind(name, *r, error), error);
}
int Dispatch(lua_State* L)
{
    auto* scene = Scene(L);
    auto* k = Instance(L);
    std::array<unsigned, 3> groups{};
    if (!scene || !k || !UInt(L, 2, groups[0]) || !UInt(L, 3, groups[1]) || !UInt(L, 4, groups[2]))
        return Reject(L, "Expected dispatch(x,y,z)");
    std::string error;
    auto ticket = scene->GpuCommands().Dispatch(*k, groups, error);
    return ticket ? Push(L, TicketMeta, ticket) : Reject(L, error);
}

int Readback(lua_State* L)
{
    auto* scene = Scene(L);
    auto* r = static_cast<VansGpuHandle*>(luaL_testudata(L, 1, ResourceMeta));
    VansGpuRange range;
    if (!scene || !r || (!lua_isnoneornil(L, 2) && (!lua_istable(L, 2) ||
        !OptionalUInt(L, 2, "x", range.x) || !OptionalUInt(L, 2, "y", range.y) ||
        !OptionalUInt(L, 2, "width", range.width) || !OptionalUInt(L, 2, "height", range.height) ||
        !OptionalUInt(L, 2, "offset", range.offset) || !OptionalUInt(L, 2, "size", range.size))))
        return Reject(L, "Expected readable resource and range");
    std::string error;
    auto ticket = scene->GpuCommands().ReadbackAsync(*r, range, error);
    return ticket ? Push(L, TicketMeta, ticket) : Reject(L, error);
}
void Integer(lua_State* L, const char* key, unsigned value) { lua_pushinteger(L, value); lua_setfield(L, -2, key); }
void String(lua_State* L, const char* key, const std::string& value) { lua_pushlstring(L, value.data(), value.size()); lua_setfield(L, -2, key); }
int Poll(lua_State* L)
{
    auto* ticket = static_cast<VansGpuTicket*>(luaL_testudata(L, 1, TicketMeta));
    if (!ticket) return Reject(L, "Expected GPU request");
    if (auto* scene = Scene(L); scene && (*ticket)->state == VansGpuResult::State::Pending) scene->GpuCommands().Poll();
    const auto& result = **ticket;
    if (result.state == VansGpuResult::State::Failed) return Reject(L, result.error);
    lua_pushboolean(L, result.state == VansGpuResult::State::Complete);
    if (result.data.empty()) return 1;
    lua_pushlstring(L, reinterpret_cast<const char*>(result.data.data()), result.data.size());
    lua_newtable(L);
    String(L, "format", result.format);
    Integer(L, "width", result.range.width);
    Integer(L, "height", result.range.height);
    Integer(L, "row_pitch", result.rowPitch);
    Integer(L, "offset", result.range.offset);
    Integer(L, "size", result.range.size);
    return 3;
}
int Sizes(lua_State* L)
{
    auto* k = Instance(L);
    if (!k) return Reject(L, "Expected compute instance");
    for (auto n : k->ThreadGroupSizes()) lua_pushinteger(L, n);
    return 3;
}
int Fields(lua_State* L)
{
    auto* k = Instance(L);
    if (!k) return Reject(L, "Expected compute instance");
    lua_newtable(L);
    int index = 0;
    for (const auto& f : k->Fields())
    {
        lua_newtable(L);
        String(L, "name", f.name);
        String(L, "type", f.type);
        String(L, "format", f.format);
        Integer(L, "offset", f.offset);
        Integer(L, "stride", f.stride);
        Integer(L, "count", f.count);
        lua_pushboolean(L, f.read); lua_setfield(L, -2, "read");
        lua_pushboolean(L, f.write); lua_setfield(L, -2, "write");
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}
using Value = Vans::VansSerializedValue;
constexpr auto MaterialMeta = "Forest.SharedMaterial";
struct Shared
{
    VansScene* scene;
    std::uint64_t epoch;
    std::string guid, shader;
};
int SharedMaterial(lua_State* L)
{
    auto* scene = Scene(L);
    const auto guid = Guid(L, 1);
    auto* material = scene && !guid.empty() ? static_cast<VansMaterial*>(scene->FindMaterialAsset(guid)) : nullptr;
    if (!material || !material->m_Config.definition) return Reject(L, "Cannot resolve shared material " + guid);
    return Push(L, MaterialMeta, Shared{scene, scene->GetRenderSceneEpoch(), guid, material->m_Config.shaderGuid.ToString()});
}
VansMaterial* Material(lua_State* L, int index)
{
    auto* handle = static_cast<Shared*>(luaL_testudata(L, index, MaterialMeta));
    auto* scene = Scene(L);
    if (!scene || !handle || scene != handle->scene || scene->GetRenderSceneEpoch() != handle->epoch) return nullptr;
    auto* material = static_cast<VansMaterial*>(scene->FindMaterialAsset(handle->guid));
    return material && material->m_Config.shaderGuid.ToString() == handle->shader ? material : nullptr;
}
void PushValue(lua_State* L, const Value& value)
{
    switch (value.kind)
    {
    case Value::Kind::Bool: lua_pushboolean(L, value.boolValue); break;
    case Value::Kind::Int: lua_pushinteger(L, value.intValue); break;
    case Value::Kind::Float: lua_pushnumber(L, value.floatValue); break;
    case Value::Kind::String: lua_pushlstring(L, value.stringValue.data(), value.stringValue.size()); break;
    case Value::Kind::Array:
        lua_newtable(L);
        for (size_t i = 0; i < value.arrayItems.size(); ++i)
        {
            PushValue(L, value.arrayItems[i]);
            lua_rawseti(L, -2, i + 1);
        }
        break;
    default: lua_pushnil(L); break;
    }
}
int MaterialValue(lua_State* L)
{
    auto* m = Material(L, 1);
    const auto key = Text(L, 2);
    if (!m) return Reject(L, "Stale material");
    const auto* v = Vans::FindObjectField(m->m_Config.values.parameters, key);
    if (!v) return Reject(L, "Unknown parameter " + key);
    PushValue(L, *v);
    return 1;
}
bool ReadValue(lua_State* L, int i, Value& v, unsigned depth = 0)
{
    switch (lua_type(L, i))
    {
    case LUA_TBOOLEAN: v = Value::Bool(lua_toboolean(L, i) != 0); return true;
    case LUA_TNUMBER: v = lua_isinteger(L, i) ? Value::Int(lua_tointeger(L, i)) : Value::Float(lua_tonumber(L, i)); return true;
    case LUA_TSTRING: v = Value::String(Text(L, i)); return true;
    case LUA_TTABLE:
    {
        const auto n = lua_rawlen(L, i);
        if (depth >= 2 || n > 65536 || (depth && n > 4)) return false;
        v = Value::Array({});
        for (size_t j = 1; j <= n; ++j)
        {
            lua_rawgeti(L, i, j);
            const bool valid = ReadValue(L, -1, v.arrayItems.emplace_back(), depth + 1);
            lua_pop(L, 1);
            if (!valid) return false;
        }
        return true;
    }
    default: return false;
    }
}
int EditMaterial(lua_State* L, const char* operation)
{
    auto* m = Material(L, 1);
    if (!m) return Reject(L, "Stale shared material");
    auto values = Value::Object({});
    std::unordered_map<std::string, VansGpuHandle> textures;
    const std::string_view op(operation);
    const auto read = [&](const std::string& key, int index)
    {
        const auto* field = m->m_Config.definition->FindField(key);
        if (!field || (op == "set_float" && field->type != Vans::VansShaderFieldType::Float) ||
            (op == "set_texture" && !field->IsTexture())) return false;
        if (field->IsTexture())
        {
            auto* r = static_cast<VansGpuHandle*>(luaL_testudata(L, index, ResourceMeta));
            if (op != "reset" && !r) return false;
            textures[key] = op == "reset" ? VansGpuHandle{} : *r;
            return true;
        }
        auto& value = values.objectFields.emplace_back(key, Value::Null()).second;
        return op == "reset" || ReadValue(L, index, value);
    };
    if (op == "edit")
    {
        if (!lua_istable(L, 2)) return Reject(L, "Expected field table");
        lua_pushnil(L);
        while (lua_next(L, 2))
        {
            const auto key = Text(L, -2);
            if (!read(key, -1)) return Reject(L, "Invalid material field " + key);
            lua_pop(L, 1);
        }
    }
    else if (!read(Text(L, 2), 3)) return Reject(L, "Invalid field or value " + Text(L, 2));
    std::string error;
    return Accepted(L, VansSceneMaterialBuilder::EditSession(*Scene(L), *m, values, textures, error), error);
}

bool Keys(lua_State* L, int index, std::initializer_list<std::string_view> allowed)
{
    index = lua_absindex(L, index);
    lua_pushnil(L);
    while (lua_next(L, index))
    {
        const auto key = Text(L, -2);
        lua_pop(L, 1);
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) { lua_pop(L, 1); return false; }
    }
    return true;
}
bool Array(lua_State* L, int index, size_t size)
{
    if (!lua_istable(L, index) || lua_rawlen(L, index) != size) return false;
    index = lua_absindex(L, index);
    lua_pushnil(L);
    while (lua_next(L, index))
    {
        unsigned i = 0;
        const bool ok = UInt(L, -2, i) && i && i <= size;
        lua_pop(L, 1);
        if (!ok) { lua_pop(L, 1); return false; }
    }
    return true;
}
bool Number(lua_State* L, int index, float& value)
{
    if (lua_type(L, index) != LUA_TNUMBER) return false;
    value = float(lua_tonumber(L, index));
    return std::isfinite(value);
}
bool Matrix(lua_State* L, int i, glm::mat4& m)
{
    if (!Array(L, i, 16)) return false;
    for (unsigned k = 0; k < 16; ++k)
    {
        lua_rawgeti(L, i, k+1);
        const bool ok = Number(L, -1, m[k / 4][k % 4]);
        lua_pop(L, 1);
        if (!ok) return false;
    }
    return true;
}
bool Element(lua_State* L, int i, VansDrawElement& out, bool top)
{
    if (!lua_istable(L, i)) return false;
    if (!top && lua_rawlen(L, i) == 16) return Matrix(L, i, out.transform);
    i = lua_absindex(L, i);
    if (!top && !Keys(L, i, {"transform","previous","kind","phaseStart","phaseEnd","load","depth"})) return false;
    lua_getfield(L, i, "transform");
    if (!Matrix(L, -1, out.transform)) return false;
    lua_pop(L, 1);
    lua_getfield(L, i, "previous");
    if (!lua_isnil(L, -1) && !Matrix(L, -1, out.previous.emplace())) return false;
    lua_pop(L, 1);
    const auto kind = StringField(L, i, "kind");
    if (kind.empty())
        return top || Keys(L, i, {"transform","previous"});
    if (kind != "foot" && kind != "tire") return false;
    const auto read = [&](const char* key, float& value) {
        lua_getfield(L, i, key);
        const bool ok = Number(L, -1, value);
        lua_pop(L, 1);
        return ok;
    };
    auto& stamp = out.stamp.emplace();
    if (!read("depth", stamp.depth)) return false;
    if (kind == "foot") return Keys(L, i, {"transform","kind","depth"});
    stamp.kind = VansStampInput::Kind::Tire;
    return read("phaseStart", stamp.phaseStart) && read("phaseEnd", stamp.phaseEnd) && read("load", stamp.load);
}
int Draw(lua_State* L, bool query)
{
    auto* scene = Scene(L);
    if (!scene || lua_gettop(L) != 1 || !lua_istable(L, 1) ||
        !Keys(L, 1, {"mesh","submesh","material","mode","transform","previous","instances","castShadows"}))
        return Reject(L, "Expected one mesh draw request with no routing or overrides");
    VansDrawRequest request;
    request.world = scene;
    request.sceneEpoch = scene->GetRenderSceneEpoch();
    lua_getfield(L, 1, "mesh");
    request.mesh = Guid(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, 1, "material");
    auto* material = Material(L, -1);
    if (!material) return Reject(L, "Expected a live shared material");
    request.material = material->m_AssetName;
    lua_pop(L, 1);
    lua_getfield(L, 1, "submesh");
    if (!lua_isnil(L, -1) && !UInt(L, -1, request.submesh.emplace())) return Reject(L, "Invalid submesh index");
    lua_pop(L, 1);
    lua_getfield(L, 1, "mode");
    const auto mode = lua_isnil(L, -1) ? "auto" : Text(L, -1);
    lua_pop(L, 1);
    if (mode == "instanced") request.mode = VansDrawMode::Instanced;
    else if (mode == "single") request.mode = VansDrawMode::Single;
    else if (mode != "auto") return Reject(L, "Unsupported draw mode");
    if (!Flag(L, 1, "castShadows", request.castShadows)) return Reject(L, "Expected boolean castShadows");
    std::string error;
    if (query) return Accepted(L, scene->CanDraw(request, error), error);
    lua_getfield(L, 1, "instances");
    if (request.mode == VansDrawMode::Instanced)
    {
        if (!Keys(L, 1, {"mesh","submesh","material","mode","instances","castShadows"}) || !lua_istable(L, -1))
            return Reject(L, "Expected only instances for instanced draw");
        const auto n = lua_rawlen(L, -1);
        if (!n || n > VansFrameDraws::Capacity || !Array(L, -1, n)) return Reject(L, "Invalid draw array");
        request.instances.resize(n);
        for (size_t i = 0; i < n; ++i)
        {
            lua_rawgeti(L, -1, i+1);
            if (!Element(L, -1, request.instances[i], false)) return Reject(L, "Invalid draw element " + std::to_string(i+1));
            lua_pop(L, 1);
        }
    }
    else if (!lua_isnil(L, -1) || !Element(L, 1, request.instances.emplace_back(), true))
        return Reject(L, "Expected one transform");
    return Accepted(L, scene->SubmitDraw(request, error), error);
}

}
void RegisterLuaGraphics(lua_State* L)
{
    const luaL_Reg materials[] = {
        {"get", MaterialValue},
        {"edit", [](lua_State* l) { return EditMaterial(l, "edit"); }},
        {"set_float", [](lua_State* l) { return EditMaterial(l, "set_float"); }},
        {"set_texture", [](lua_State* l) { return EditMaterial(l, "set_texture"); }},
        {"reset", [](lua_State* l) { return EditMaterial(l, "reset"); }}, {nullptr, nullptr}};
    Register<Shared>(L, MaterialMeta, materials);
    const luaL_Reg graphics[] = {{"shared", SharedMaterial},
        {"draw", [](lua_State* l) { return Draw(l, false); }},
        {"can_draw", [](lua_State* l) { return Draw(l, true); }}, {nullptr, nullptr}};
    lua_newtable(L);
    luaL_setfuncs(L, graphics, 0);
    lua_setglobal(L, "graphics");
    const luaL_Reg kernels[] = {
        {"get_thread_group_sizes", Sizes}, {"fields", Fields}, {"dispatch", Dispatch},
        {"set_texture", [](lua_State* l) { return BindResource(l, true); }},
        {"set_buffer", [](lua_State* l) { return BindResource(l, false); }},
        {"set_float", [](lua_State* l) { return SetValue(l, "float"); }},
        {"set_int", [](lua_State* l) { return SetValue(l, "int"); }},
        {"set_uint", [](lua_State* l) { return SetValue(l, "uint"); }},
        {"set_vec2", [](lua_State* l) { return SetValue(l, "vec2"); }},
        {"set_vec3", [](lua_State* l) { return SetValue(l, "vec3"); }},
        {"set_vec4", [](lua_State* l) { return SetValue(l, "vec4"); }}, {nullptr, nullptr}};
    const luaL_Reg tickets[] = {{"poll", Poll}, {nullptr, nullptr}};
    const luaL_Reg gpu[] = {
        {"texture2d", [](lua_State* l) { return CreateResource(l, true); }},
        {"buffer", [](lua_State* l) { return CreateResource(l, false); }},
        {"compute", CreateKernel}, {"output", OpenOutput}, {"readback_async", Readback}, {nullptr, nullptr}};
    Register<Kernel>(L, KernelMeta, kernels);
    Register<VansGpuHandle>(L, ResourceMeta, nullptr);
    Register<VansGpuTicket>(L, TicketMeta, tickets);
    lua_newtable(L);
    luaL_setfuncs(L, gpu, 0);
    lua_setglobal(L, "gpu");
}
}
