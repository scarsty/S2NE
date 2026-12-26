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
        unsigned id, group, bit, mask;
    };
    static constexpr std::array<Oracle, 7> records{ { { 55, 5, 2, 2 },
        { 37, 3, 4, 8 },
        { 44, 4, 1, 0x80 },
        { 46, 4, 3, 0x100 },
        { 58, 5, 5, 0x200 },
        { 86, 8, 3, 0x400 },
        { 92, 8, 9, 0x800 } } };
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
