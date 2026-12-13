#pragma once
#include <array>

namespace s2ne
{
// S1 2D29D 与 NE 的战场朝向编号不同；仅在读 S1 关卡和原始动作表时转换。
inline constexpr std::array<unsigned, 4> s1_to_battle_direction{ 2, 0, 3, 1 };
inline constexpr std::array<unsigned, 4> battle_to_s1_direction{ 1, 3, 0, 2 };

constexpr auto s1_sequence_index(unsigned sequence) -> unsigned
{
    return (sequence & ~3u) | battle_to_s1_direction[sequence & 3];
}
}    //namespace s2ne
