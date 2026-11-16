#pragma once

#include <filesystem>

struct lua_State;

// 与 Lua loadfile 一样，在栈顶留下编译后的函数或错误对象。
int VansLoadLuaFile(lua_State* state, const std::filesystem::path& path);
void VansInstallLuaFileReaders(lua_State* state);
