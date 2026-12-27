#include "VansLuaFileReader.h"
#include "../IOCore/VansReadFile.h"

#include "lua.h"
#include "lauxlib.h"

#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace
{
constexpr std::uint64_t MaxLuaChunkBytes = 64 * 1024 * 1024;
char projectPathKey;
char projectPatternsKey;
char fileModulesKey;

std::string RegistryString(lua_State* state, const void* key)
{
    lua_rawgetp(state, LUA_REGISTRYINDEX, key);
    const char* value = lua_tostring(state, -1);
    std::string result = value ? value : "";
    lua_pop(state, 1);
    return result;
}

void SetRegistryString(lua_State* state, const void* key, const std::string& value)
{
    lua_pushlstring(state, value.data(), value.size());
    lua_rawsetp(state, LUA_REGISTRYINDEX, key);
}

template<class Visit>
void ForEachLuaPath(std::string_view path, Visit visit)
{
    while (!path.empty())
    {
        const auto separator = path.find(LUA_PATH_SEP);
        visit(path.substr(0, separator));
        if (separator == std::string_view::npos)
            break;
        path.remove_prefix(separator + 1);
    }
}

void ForgetFileModules(lua_State* state)
{
    lua_rawgetp(state, LUA_REGISTRYINDEX, &fileModulesKey);
    lua_getfield(state, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    if (lua_istable(state, -2) && lua_istable(state, -1))
    {
        lua_pushnil(state);
        while (lua_next(state, -3) != 0)
        {
            lua_pop(state, 1);
            lua_pushvalue(state, -1);
            lua_pushnil(state);
            lua_rawset(state, -4);
        }
    }
    lua_pop(state, 2);
    lua_newtable(state);
    lua_rawsetp(state, LUA_REGISTRYINDEX, &fileModulesKey);
}

std::filesystem::path DecodeLuaPath(const char* filename)
{
    try
    {
        return std::filesystem::u8path(filename);
    }
    catch (const std::system_error&)
    {
        // Lua 字符串也可以包含无效的文件名编码。
        return {};
    }
}

int CompileLuaFile(lua_State* state, const Vans::VansReadFileLease& file,
    const std::string& filename, const char* mode, VansLuaEntryChunk* previous = nullptr)
{
    std::string bytes;
    if (const auto readError = Vans::VansReadAll(file, bytes, MaxLuaChunkBytes))
    {
        lua_pushfstring(state, "cannot read %s: %s", filename.c_str(), readError.Message().c_str());
        return LUA_ERRFILE;
    }

    // Read through the mounted file provider every time. The exact source, including
    // edits during a pass, decides reuse. Loading a dump gives each script fresh upvalues.
    const std::string sourceName = "@" + filename;
    if (previous && previous->filename == filename && previous->source == bytes &&
        !previous->bytecode.empty())
        return luaL_loadbufferx(state, previous->bytecode.data(), previous->bytecode.size(), sourceName.c_str(), "b");

    std::string_view chunk(bytes);
    if (chunk.substr(0, 3) == "\xef\xbb\xbf")
        chunk.remove_prefix(3);
    if (!chunk.empty() && chunk.front() == '#')
    {
        const auto newline = chunk.find('\n');
        if (newline == std::string_view::npos)
            chunk.remove_prefix(chunk.size());
        else
        {
            // 文本保留换行以匹配原行号，二进制 chunk 从签名字节开始。
            const bool isBinary = newline + 1 < chunk.size() && chunk[newline + 1] == LUA_SIGNATURE[0];
            chunk.remove_prefix(newline + isBinary);
        }
    }
#if defined(_WIN32)
    // Lua 原文本读取以 Ctrl+Z 为文件终止符，二进制 chunk 按原始字节读取。
    if (!chunk.empty() && chunk.front() != LUA_SIGNATURE[0])
        chunk = chunk.substr(0, chunk.find('\x1a'));
#endif
    const int result = luaL_loadbufferx(state, chunk.data(), chunk.size(), sourceName.c_str(), mode);
    if (previous && result == LUA_OK && !chunk.empty() && chunk.front() != LUA_SIGNATURE[0])
    {
        previous->bytecode.clear();
        const auto append = [](lua_State*, const void* data, std::size_t size, void* out) {
            static_cast<std::string*>(out)->append(static_cast<const char*>(data), size);
            return 0;
        };
        if (lua_dump(state, append, &previous->bytecode, 0) != 0)
            previous->bytecode.clear();
        previous->filename = filename;
        previous->source = std::move(bytes);
    }
    return result;
}

int LoadLuaFile(lua_State* state, const std::filesystem::path& path, const char* mode,
    VansLuaEntryChunk* previous = nullptr)
{
    const std::string filename = path.u8string();
    Vans::VansReadFileLease file;
    if (const auto openError = Vans::VansOpenRead(path, file))
    {
        lua_pushfstring(state, "cannot open %s: %s", filename.c_str(), openError.Message().c_str());
        return LUA_ERRFILE;
    }
    return CompileLuaFile(state, file, filename, mode, previous);
}

int LoadOptionalLuaFile(lua_State* state, const char* filename, const char* mode)
{
    // 无文件名时 Lua 从宿主的标准输入读取。
    return filename ? LoadLuaFile(state, DecodeLuaPath(filename), mode)
                    : luaL_loadfilex(state, nullptr, mode);
}

int LuaLoadFile(lua_State* state)
{
    const char* filename = luaL_optstring(state, 1, nullptr);
    const char* mode = luaL_optstring(state, 2, nullptr);
    const bool hasEnvironment = !lua_isnone(state, 3);
    if (LoadOptionalLuaFile(state, filename, mode) != LUA_OK)
    {
        lua_pushnil(state);
        lua_insert(state, -2);
        return 2;
    }
    if (hasEnvironment)
    {
        lua_pushvalue(state, 3);
        if (!lua_setupvalue(state, -2, 1))
            lua_pop(state, 1);
    }
    return 1;
}

int LuaDoFileContinuation(lua_State* state, int, lua_KContext)
{
    return lua_gettop(state) - 1;
}

int LuaDoFile(lua_State* state)
{
    const char* filename = luaL_optstring(state, 1, nullptr);
    lua_settop(state, 1);
    if (LoadOptionalLuaFile(state, filename, nullptr) != LUA_OK)
        return lua_error(state);
    lua_callk(state, 0, LUA_MULTRET, 0, LuaDoFileContinuation);
    return LuaDoFileContinuation(state, 0, 0);
}

bool FindLuaFile(lua_State* state, const char* name, const char* path,
    const char* separator, const char* replacement,
    Vans::VansReadFileLease& file, std::string& filename)
{
    if (*separator)
        name = luaL_gsub(state, name, separator, replacement);
    std::string_view candidates(luaL_gsub(state, path, LUA_PATH_MARK, name));
    std::string missing;
    while (!candidates.empty())
    {
        const auto delimiter = candidates.find(LUA_PATH_SEP);
        filename.assign(candidates.substr(0, delimiter));
        if (!filename.empty() && !Vans::VansOpenRead(DecodeLuaPath(filename.c_str()), file))
            return true;
        if (!missing.empty())
            missing += "\n\t";
        missing += "no file '" + filename + "'";
        if (delimiter == std::string_view::npos)
            break;
        candidates.remove_prefix(delimiter + 1);
    }
    if (missing.empty())
        missing = "no file ''";
    lua_pushlstring(state, missing.data(), missing.size());
    return false;
}

int LoadLuaModule(lua_State* state, const char* name, const char* path)
{
    Vans::VansReadFileLease file;
    std::string filename;
    if (!FindLuaFile(state, name, path, ".", LUA_DIRSEP, file, filename))
        return 1;
    if (CompileLuaFile(state, file, filename, nullptr) != LUA_OK)
    {
        lua_pushfstring(state, "error loading module '%s' from file '%s':\n\t%s",
            name, filename.c_str(), lua_tostring(state, -1));
        return 0;
    }
    lua_pushlstring(state, filename.data(), filename.size());
    return 2;
}

int SearchLuaModule(lua_State* state)
{
    const char* name = luaL_checkstring(state, 1);
    lua_getfield(state, lua_upvalueindex(1), "path");
    const char* path = lua_tostring(state, -1);
    if (!path)
        return luaL_error(state, "'package.path' must be a string");
    const int resultCount = LoadLuaModule(state, name, path);
    if (resultCount == 2)
    {
        lua_rawgetp(state, LUA_REGISTRYINDEX, &fileModulesKey);
        lua_pushboolean(state, 1);
        lua_setfield(state, -2, name);
        lua_pop(state, 1);
    }
    return resultCount == 0 ? lua_error(state) : resultCount;
}

int SearchLuaPath(lua_State* state)
{
    const char* name = luaL_checkstring(state, 1);
    const char* path = luaL_checkstring(state, 2);
    const char* separator = luaL_optstring(state, 3, ".");
    const char* replacement = luaL_optstring(state, 4, LUA_DIRSEP);
    Vans::VansReadFileLease file;
    std::string filename;
    if (FindLuaFile(state, name, path, separator, replacement, file, filename))
    {
        lua_pushlstring(state, filename.data(), filename.size());
        return 1;
    }
    lua_pushnil(state);
    lua_insert(state, -2);
    return 2;
}
}

int VansLoadLuaFile(lua_State* state, const std::filesystem::path& path, VansLuaEntryChunk* previous)
{
    return LoadLuaFile(state, path, nullptr, previous);
}

void VansInstallLuaFileReaders(lua_State* state)
{
    lua_newtable(state);
    lua_rawsetp(state, LUA_REGISTRYINDEX, &fileModulesKey);

    lua_pushcfunction(state, LuaLoadFile);
    lua_setglobal(state, "loadfile");
    lua_pushcfunction(state, LuaDoFile);
    lua_setglobal(state, "dofile");

    lua_getglobal(state, "package");
    lua_pushcfunction(state, SearchLuaPath);
    lua_setfield(state, -2, "searchpath");
    lua_getfield(state, -1, "searchers");
    lua_pushvalue(state, -2);
    lua_pushcclosure(state, SearchLuaModule, 1);
    lua_rawseti(state, -2, 2); // Lua 源文件搜索。preload 与原生动态库搜索保持原有顺序。
    lua_pop(state, 2);
}

void VansSetLuaProjectBinaryRoot(lua_State* state, const std::filesystem::path& root)
{
    if (!state)
        return;
    lua_getglobal(state, "package");
    if (lua_istable(state, -1))
    {
        if (root.empty())
            lua_pushnil(state);
        else
        {
            const auto directory = root.generic_u8string();
            lua_pushlstring(state, directory.data(), directory.size());
        }
        lua_setfield(state, -2, "projectBinaryRoot");
    }
    lua_pop(state, 1);
}

void VansInstallLuaProjectSearchPath(lua_State* state, const std::filesystem::path& projectRoot,
    const std::vector<std::string>& relativeRoots, bool reloadModules)
{
    if (!state)
        return;

    const auto root = projectRoot.lexically_normal();
    const auto projectPath = root.generic_u8string();
    std::string patterns;
    Vans::VansDirectoryMount project;
    if (!relativeRoots.empty() && !Vans::VansMountDirectory(root, project))
    {
        for (const auto& relative : relativeRoots)
        {
            std::filesystem::path directory;
            if (project.ResolvePath(std::filesystem::u8path(relative), directory) ||
                directory.generic_u8string().find_first_of(";?") != std::string::npos)
                continue;
            patterns += (directory / "?.lua").generic_u8string() + LUA_PATH_SEP;
            patterns += (directory / "?" / "init.lua").generic_u8string() + LUA_PATH_SEP;
        }
    }
    const auto previousPatterns = RegistryString(state, &projectPatternsKey);
    if (!reloadModules && patterns == previousPatterns && projectPath == RegistryString(state, &projectPathKey))
        return;

    lua_getglobal(state, "package");
    if (!lua_istable(state, -1))
    {
        lua_pop(state, 1);
        return;
    }

    SetRegistryString(state, &projectPatternsKey, patterns);
    lua_getfield(state, -1, "path");
    const char* currentPath = lua_tostring(state, -1);
    std::unordered_set<std::string_view> ownedPatterns;
    ForEachLuaPath(previousPatterns, [&](std::string_view pattern) { ownedPatterns.insert(pattern); });
    ForEachLuaPath(currentPath ? currentPath : "", [&](std::string_view pattern)
    {
        if (!ownedPatterns.count(pattern))
        {
            patterns.append(pattern);
            patterns += LUA_PATH_SEP;
        }
    });
    lua_pop(state, 1);
    lua_pushlstring(state, patterns.data(), patterns.size());
    lua_setfield(state, -2, "path");
    lua_pop(state, 1);
    ForgetFileModules(state);

    VansSetLuaProjectBinaryRoot(state, root.empty() ? std::filesystem::path{} : root / "Binaries" / "Windows");
    SetRegistryString(state, &projectPathKey, projectPath);
}
