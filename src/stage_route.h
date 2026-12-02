#pragma once

namespace s2ne
{
inline constexpr bool is_custom_stage(unsigned id) { return id >= 201; }
inline constexpr bool is_fourth_stage(unsigned id) { return id >= 401 && id <= 502; }
inline constexpr unsigned original_stage_id(unsigned id) { return id >= 201 && id <= 400 ? id - 200 : id; }
}    // namespace s2ne
