#pragma once

#include <filesystem>

namespace VansTests
{
inline std::filesystem::path FixtureWorkspace(const char* project = "AnimationV2Project")
{
    auto path = std::filesystem::current_path();
    while (!std::filesystem::is_regular_file(path / project / "ForestProject.json"))
    {
        if (path == path.root_path()) return {};
        path = path.parent_path();
    }
    return path;
}
}
