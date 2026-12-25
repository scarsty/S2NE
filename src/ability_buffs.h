#pragma once
#include "events.h"
namespace s2ne
{
struct AbilityBuffs
{
    struct Oracle
    {
        unsigned id, group, bit, visual, color, tint;
    };
    static constexpr std::array<Oracle, 12> records{ { { 22, 2, 1, 22, 108, 35 },
        { 23, 2, 2, 23, 139, 35 },
        { 28, 2, 7, 28, 140, 45 },
        { 42, 3, 9, 42, 233, 20 },
        { 47, 4, 4, 47, 0, 0 },
        { 57, 5, 4, 59, 233, 20 },
        { 76, 7, 1, 68, 233, 40 },
        { 78, 7, 3, 110, 233, 65 },
        { 79, 7, 4, 71, 222, 60 },
        { 84, 8, 1, 74, 233, 45 },
        { 89, 8, 6, 79, 233, 50 },
        { 91, 8, 8, 81, 233, 55 } } };
    static constexpr const Oracle* find(unsigned id)
    {
        for (const auto& r : records)
        {
            if (r.id == id) { return &r; }
        }
        return nullptr;
    }
    static Result<bool> apply(Events::Unit& target, unsigned effect, int power, int duration);
};
}    //namespace s2ne
