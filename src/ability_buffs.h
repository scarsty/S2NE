#pragma once
#include "events.h"
namespace s2ne
{
struct AbilityBuffs
{
    struct Oracle
    {
        unsigned id, group, bit;
    };
    static constexpr std::array<Oracle, 12> records{ { { 22, 2, 1 },
        { 23, 2, 2 },
        { 28, 2, 7 },
        { 42, 3, 9 },
        { 47, 4, 4 },
        { 57, 5, 4 },
        { 76, 7, 1 },
        { 78, 7, 3 },
        { 79, 7, 4 },
        { 84, 8, 1 },
        { 89, 8, 6 },
        { 91, 8, 8 } } };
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
