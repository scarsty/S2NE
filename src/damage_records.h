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
        unsigned id, dispatch;
        bool second;
    };
    static constexpr std::array<Oracle, 50> records{ {
        { 7, 0, false },
        { 11, 0, false },
        { 14, 0, false },
        { 16, 0, false },
        { 19, 0, false },
        { 20, 0, false },
        { 21, 0, false },
        { 24, 0, false },
        { 26, 8, false },
        { 27, 0, false },
        { 30, 10, false },
        { 31, 0, false },
        { 36, 0, false },
        { 41, 0, false },
        { 43, 0, false },
        { 49, 0, false },
        { 59, 9, false },
        { 62, 0, false },
        { 63, 9, false },
        { 75, 10, false },
        { 77, 0, false },
        { 80, 0, false },
        { 81, 0, false },
        { 82, 10, false },
        { 83, 0, true },
        { 85, 0, true },
        { 87, 0, true },
        { 90, 10, true },
        { 93, 0, true },
        { 94, 0, true },
        { 95, 4, true },
        { 97, 10, true },
        { 98, 0, true },
        { 99, 0, true },
        { 100, 0, true },
        { 101, 0, true },
        { 102, 0, true },
        { 103, 0, true },
        { 104, 0, true },
        { 105, 0, true },
        { 106, 0, true },
        { 107, 0, true },
        { 108, 5, true },
        { 109, 6, true },
        { 110, 0, true },
        { 111, 0, true },
        { 112, 0, true },
        { 113, 0, true },
        { 114, 9, true },
        { 115, 0, true },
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
