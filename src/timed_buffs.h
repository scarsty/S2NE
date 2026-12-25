#pragma once
#include <array>
#include <cstdint>
namespace s2ne
{
// 4668F0 reverse repne table: these are effect operands, not switch indexes.
struct TimedBuffs
{
    struct Oracle
    {
        unsigned id, group, bit, mask, visual, color, tint;
    };
    static constexpr std::array<Oracle, 7> records{ { { 55, 5, 2, 2, 57, 0, 0 },
        { 37, 3, 4, 8, 37, 245, 50 },
        { 44, 4, 1, 0x80, 44, 59, 25 },
        { 46, 4, 3, 0x100, 46, 138, 50 },
        { 58, 5, 5, 0x200, 60, 233, 20 },
        { 86, 8, 3, 0x400, 76, 233, 45 },
        { 92, 8, 9, 0x800, 82, 137, 60 } } };
    static constexpr const Oracle* find(unsigned id)
    {
        for (const auto& r : records)
        {
            if (r.id == id) { return &r; }
        }
        return nullptr;
    }
};
}    //namespace s2ne
