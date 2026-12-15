#pragma once

#include <filesystem>
#include <string>
#include <vector>

struct lua_State;

// 与 Lua loadfile 一样，在栈顶留下编译后的函数或错误对象。
int VansLoadLuaFile(lua_State* state, const std::filesystem::path& path);
void VansInstallLuaFileReaders(lua_State* state);
void VansInstallLuaProjectSearchPath(lua_State* state, const std::filesystem::path& projectRoot,
    const std::vector<std::string>& relativeRoots, bool reloadModules = false);
void VansSetLuaProjectBinaryRoot(lua_State* state, const std::filesystem::path& root);
