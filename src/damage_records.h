#pragma once
#include <array>
#include <cstdint>
namespace s2ne
{
struct DamageRecords
{
    static constexpr bool ordinary_sword(unsigned id)
    {
        switch (id)
        {
        case 7:
        case 11:
        case 14:
        case 16:
        case 19:
        case 20:
        case 21:
        case 24:
        case 26:
        case 30:
        case 27:
        case 31:
        case 36:
        case 41:
        case 43:
        case 49:
        case 59:
        case 62:
        case 63:
        case 77:
        case 75:
        case 82:
        case 90:
        case 94:
        case 95:
        case 97:
        case 108:
        case 109:
        case 80:
        case 81:
        case 83:
        case 85:
        case 87:
        case 93:
        case 98:
        case 99:
        case 100:
        case 101:
        case 102:
        case 103:
        case 104:
        case 105:
        case 106:
        case 107:
        case 110:
        case 111:
        case 112:
        case 113:
        case 114:
        case 115:
            return true;
        default: return false;
        }
    }
    struct Oracle
    {
        unsigned id, visual, dispatch, color, tint;
        bool second;
    };
    static constexpr std::array<Oracle, 50> records{ {
        { 7, 7, 0, 233, 60, false },
        { 11, 11, 0, 233, 0, false },
        { 14, 14, 0, 233, 50, false },
        { 16, 16, 0, 233, 65, false },
        { 19, 19, 0, 233, 65, false },
        { 20, 20, 0, 233, 75, false },
        { 21, 21, 0, 176, 35, false },
        { 24, 24, 0, 245, 50, false },
        { 26, 26, 8, 106, 45, false },
        { 27, 27, 0, 139, 45, false },
        { 30, 30, 10, 245, 25, false },
        { 31, 70, 0, 233, 65, false },
        { 36, 36, 0, 223, 35, false },
        { 41, 41, 0, 233, 60, false },
        { 43, 43, 0, 59, 25, false },
        { 49, 50, 0, 233, 50, false },
        { 59, 24, 9, 233, 50, false },
        { 62, 64, 0, 233, 75, false },
        { 63, 112, 9, 233, 60, false },
        { 75, 67, 10, 233, 40, false },
        { 77, 69, 0, 57, 40, false },
        { 80, 66, 0, 233, 70, false },
        { 81, 72, 0, 233, 65, false },
        { 82, 113, 10, 233, 65, false },
        { 83, 73, 0, 233, 40, true },
        { 85, 75, 0, 233, 50, true },
        { 87, 77, 0, 233, 50, true },
        { 90, 80, 10, 233, 50, true },
        { 93, 83, 0, 233, 50, true },
        { 94, 84, 0, 233, 35, true },
        { 95, 85, 4, 233, 25, true },
        { 97, 90, 10, 233, 40, true },
        { 98, 91, 0, 233, 35, true },
        { 99, 92, 0, 233, 50, true },
        { 100, 93, 0, 233, 50, true },
        { 101, 94, 0, 233, 50, true },
        { 102, 95, 0, 233, 50, true },
        { 103, 96, 0, 233, 50, true },
        { 104, 97, 0, 233, 60, true },
        { 105, 99, 0, 233, 35, true },
        { 106, 100, 0, 233, 35, true },
        { 107, 101, 0, 233, 45, true },
        { 108, 102, 5, 233, 50, true },
        { 109, 104, 6, 233, 50, true },
        { 110, 105, 0, 233, 55, true },
        { 111, 106, 0, 233, 50, true },
        { 112, 107, 0, 233, 65, true },
        { 113, 108, 0, 233, 10, true },
        { 114, 114, 9, 233, 65, true },
        { 115, 108, 0, 233, 0, true },
    } };
    static constexpr const Oracle* find(unsigned id)
    {
        for (const auto& record : records)
        {
            if (record.id == id) { return &record; }
        }
        return nullptr;
    }
};
}    //namespace s2ne
