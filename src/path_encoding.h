#pragma once
#include <filesystem>
#include <string>

namespace s2ne
{
inline auto path_utf8(const std::filesystem::path& path) -> std::string
{
    const auto bytes = path.u8string();
    return { reinterpret_cast<const char*>(bytes.data()), bytes.size() };
}
}    //namespace s2ne
