#include "script_predicates.h"

namespace s2ne
{
auto script_refresh_role(Events::Unit& unit, unsigned percentage, int carry_limit, bool doubled_mp) -> void
{
    // 使用标准NE禁止恢复状态；DR22541的模式18恢复不显示浮字。
    const uint8_t status = unit.action_status_runtime ? (*unit.action_status_runtime)[0x3E] : unit.status3e;
    if (!(status & 1))
    {
        auto restore = [percentage](int& current, int maximum, int limit, bool doubled)
        {
            const int value = int16_t(current), ceiling = int16_t(maximum);
            if (value >= ceiling) { return; }
            int amount = ceiling * int(percentage) / 100;
            if (doubled) { amount *= 2; }
            current = int16_t(value + std::min({ std::max(5, amount), ceiling - value, limit }));
        };
        restore(unit.hp, unit.max_hp, 200, false);
        if (int16_t(unit.max_mp) > 0) { restore(unit.mp, unit.max_mp, 100, doubled_mp); }
        if (int16_t(unit.max_st) > 0) { restore(unit.st, unit.max_st, 100, false); }
    }
    int carry = std::min(int(int16_t(unit.action_points)), int(int8_t(carry_limit)));
    if (int(int16_t(unit.base_action_points)) + carry >= 120) { carry = 0; }
    unit.carry_points = carry;
    unit.action_points = int16_t(unit.base_action_points + carry);
    unit.action_state = 0;
    unit.status34 = 0;
    if (unit.action_status_runtime)
    {
        auto& bytes = *unit.action_status_runtime;
        bytes[0x2D] = 0;
        std::fill(bytes.begin() + 0x34, bytes.begin() + 0x38, 0);
    }
}

auto script_percentage_hp(int maximum, int current, int percentage) -> int
{
    const int damage = int(int16_t(uint16_t(maximum))) * int(int16_t(uint16_t(percentage))) / 100;
    return script_fixed_hp(current, damage);
}

auto script_fixed_hp(int current, int damage) -> int
{
    return std::max(0, int(int16_t(uint16_t(uint32_t(current) - uint32_t(damage)))));
}

auto script_event_hp(const Events& events, size_t event, const Events::Unit& unit) -> int
{
    if (events.condition(event) == 37 || events.condition(event) == 38) { return unit.hp; }
    if (events.condition(event) == 35) { return script_fixed_hp(unit.hp, events.event_word(event, 7)); }
    return script_percentage_hp(unit.max_hp, unit.hp, events.event_word(event, 7));
}

auto script_hp_death_required(const Events& events, size_t event, const Events::Unit& unit) -> bool
{
    return (unit.status_flags & 0xA0) == 0x80 && (events.condition(event) == 37 || events.condition(event) == 38 || !script_event_hp(events, event, unit));
}

auto original_script_role(Events& events, int id) -> Events::Unit*
{
    for (bool hostile : { false, true })
    {
        for (auto& unit : events.units)
        {
            if (unit.hostile() == hostile && int(unit.id) == id) { return &unit; }
        }
    }
    return nullptr;
}

auto script_present_role(const Events& events, int id) -> const Events::Unit*
{
    for (bool hostile : { false, true })
    {
        for (const auto& unit : events.units)
        {
            if (unit.hostile() == hostile && int(unit.id) == id && (unit.status_flags & 0xA0) == 0x80) { return &unit; }
        }
    }
    return nullptr;
}

auto original_death_state_handler_supported(unsigned type, unsigned condition) -> bool
{
    return (type == 13 && (condition == 5 || condition == 6)) || (type == 20 && condition == 0) || (type == 14 && condition <= 1) || (type == 12 && (condition == 25 || condition == 29 || condition == 31 || condition == 34 || condition == 35 || condition == 36 || condition == 37 || condition == 38)) || (type == 9 && condition == 6) || (type == 8 && condition == 8);
}

auto original_death_state_handler(Events& events, size_t event) -> Result<bool>
{
    if (!original_death_state_handler_supported(events.type(event), events.condition(event)))
    {
        return Result<bool>::failure(make_error("Unsupported synchronous state handler"));
    }
    if (events.type(event) == 20)
    {
        const int slot = events.event_word(event, 5);
        if (!events.script_statistics || slot < 1 || slot > 6)
        {
            return Result<bool>::failure(make_error("Script statistics baseline or index unavailable"));
        }
        auto& value = events.script_statistics->at(size_t(slot - 1));
        value = int32_t(uint32_t(value) + uint32_t(events.event_word(event, 7)));
        return Result<bool>::success(true);
    }
    if (events.type(event) == 13)
    {
        if (!events.victory_media) { events.victory_media.emplace(); }
        auto& media = *events.victory_media;
        if (events.condition(event) == 5) { media[0] = uint16_t(events.event_word(event, 5)); }
        else
        {
            for (unsigned i = 0; i < 3; ++i) { media[i + 1] = uint16_t(events.event_word(event, 5 + i * 2)); }
        }
        return Result<bool>::success(true);
    }
    // 4209C4仅重绘战场，420A20返回成功；事件消耗及完成旗标仍由41BA56执行。
    if (events.type(event) == 8) { return Result<bool>::success(true); }
    if (events.type(event) == 9)
    {
        events.script_route = events.event_word(event, 5);
        return Result<bool>::success(true);
    }
    auto* unit = original_script_role(events, events.event_word(event, 5));
    if (!unit) { return Result<bool>::success(false); }
    if (events.type(event) == 12 && (events.condition(event) == 34 || events.condition(event) == 35 || events.condition(event) == 37 || events.condition(event) == 38))
    {
        if ((unit->status_flags & 0xA0) != 0x80) { return Result<bool>::success(true); }
        const int hp = script_event_hp(events, event, *unit);
        if (script_hp_death_required(events, event, *unit)) { return Result<bool>::failure(make_error("Script HP requires synchronous death transaction")); }
        unit->hp = hp;
        return Result<bool>::success(true);
    }
    if (events.type(event) == 12 && events.condition(event) == 29)
    {
        unit->status_flags = (unit->status_flags | 0x40u) & ~0x80u;
        return Result<bool>::success(true);
    }
    if (events.type(event) == 12 && events.condition(event) == 36)
    {
        if ((unit->status_flags & 0xA0) == 0x80)
        {
            unit->status_flags &= ~0x80u;
            if (unit->action_status_runtime) { (*unit->action_status_runtime)[0x33] = uint8_t(unit->status_flags); }
            events.rebuild_army_modes(0);
        }
        return Result<bool>::success(true);
    }
    if (events.type(event) == 12 && events.condition(event) == 31)
    {
        if (!(unit->status_flags & 0x20) && (unit->status_flags & 0x80))
        {
            unit->action_state = 2;
            if (unit->action_status_runtime) { (*unit->action_status_runtime)[0x2D] = 2; }
        }
        return Result<bool>::success(true);
    }
    if (events.type(event) == 14 && events.condition(event) == 1)
    {
        // 原4219EC调用462DD0，对主军关系列累加；不要求角色已在战场登场。
        const int subject = events.event_word(event, 5);
        if (subject < 1 || subject > 40) { return Result<bool>::success(false); }
        for (auto& member : events.units)
        {
            if (!member.hostile() && member.persistent_role6 == 0 && !(member.status_flags & 0x40))
            {
                auto& value = member.relationships[size_t(subject - 1)];
                value = std::clamp(value + events.event_word(event, 7), -128, 127);
            }
        }
        return Result<bool>::success(true);
    }
    if (events.type(event) == 14)
    {
        const int other = events.event_word(event, 7);
        if (other < 1 || other > 40) { return Result<bool>::success(false); }
        auto& relationship = unit->relationships[size_t(other - 1)];
        relationship = std::clamp(relationship + events.event_word(event, 9), -128, 127);
    }
    else if (!(unit->status_flags & 0x20) && (unit->status_flags & 0x80))
    {
        // 原461149对死亡／未出场角色直接成功返回；25仅写WORD+0Ah。
        unit->ai_role10 = events.event_word(event, 9);
        if (unit->action_status_runtime)
        {
            auto& runtime = *unit->action_status_runtime;
            runtime[0x0A] = uint8_t(unit->ai_role10);
            runtime[0x0B] = uint8_t(unsigned(unit->ai_role10) >> 8);
        }
    }
    return Result<bool>::success(true);
}

auto original_flag_predicate(Events& events, size_t event) -> std::optional<bool>
{
    unsigned condition = events.condition(event);
    if (events.type(event) != 9 || (condition > 5 && condition != 7 && condition != 8)) { return std::nullopt; }
    int trigger = events.event_word(event, 3);
    if (condition <= 5 && (trigger < 1 || trigger > 80 || !events.flags[size_t(trigger - 1)])) { return false; }
    if (!condition) { return true; }
    if (condition == 5)
    {
        for (unsigned offset : { 5u, 7u, 9u })
        {
            const int flag = events.event_word(event, offset);
            if (flag >= 1 && flag <= 80) { events.flags[size_t(flag - 1)] = 0; }
        }
        return true;
    }
    std::array<int, 3> operands{};
    size_t count = 0;
    for (unsigned offset : { 5u, 7u, 9u })
    {
        int flag = events.event_word(event, offset);
        if (flag >= 1 && flag <= 80) { operands[count++] = flag; }
    }
    if (!count) { return false; }
    bool all = true, any = false;
    for (size_t i = 0; i < count; ++i)
    {
        bool set = events.flags[size_t(operands[i] - 1)] != 0;
        all = all && set;
        any = any || set;
    }
    bool matched = condition <= 2 ? all : any;
    if (matched && (condition == 2 || condition == 4 || condition == 8))
    {
        for (size_t i = 0; i < count; ++i) { events.flags[size_t(operands[i] - 1)] = 0; }
    }
    return matched;
}

auto original_currency_handler(Events& events, size_t event) -> bool
{
    int condition = events.condition(event);
    if (events.type(event) != 11 || (condition != 11 && condition != 12))
    {
        return false;
    }
    if (!events.campaign_currencies)
    {
        report_error(make_error("Original currency baseline unavailable"));
        return false;
    }
    auto& value = events.campaign_currencies->at(size_t(condition - 11));
    value = int32_t(uint32_t(value) + uint32_t(events.event_word(event, 5)));
    return true;
}

auto original_role_predicate(const Events& events, size_t event) -> std::optional<bool>
{
    if (events.type(event) != 11)
    {
        return std::nullopt;
    }
    int condition = events.condition(event), id = events.event_word(event, 5);
    if (condition >= 18 && condition <= 20)
    {
        bool found = false;
        for (const auto& unit : events.units)
        {
            if (unit.hostile() != (condition == 19) || int(unit.id) != id
                || (unit.status_flags & 0x20) || !(unit.status_flags & 0x80)) { continue; }
            const auto item = unsigned(events.event_word(event, 7));
            found = item && std::find(unit.equipment.begin(), unit.equipment.end(), item) != unit.equipment.end();
            break;
        }
        return condition == 20 ? !found : found;
    }
    if (condition == 17)
    {
        const int comparison = events.event_word(event, 7);
        if (comparison == 1) { return id > int(events.difficulty); }
        if (comparison == 2) { return id == int(events.difficulty); }
        if (comparison == 3) { return id < int(events.difficulty); }
        return false;
    }
    if (condition >= 13 && condition <= 16)
    {
        bool present = false;
        for (const auto& unit : events.units)
        {
            if (int(unit.id) != id) { continue; }
            if (condition == 13 || condition == 15)
            {
                present = !(unit.status_flags & 0x40) || (unit.status_flags & 0x80);
            }
            else
            {
                present = !(unit.status_flags & 0x20) && (unit.status_flags & 0x80);
            }
            if (present) { break; }
        }
        return condition >= 15 ? !present : present;
    }
    auto allied = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
        {
            return !u.hostile() && int(u.id) == id;
        });
    auto any = allied;
    if (any == events.units.end())
    {
        any = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
            {
                return u.hostile() && int(u.id) == id;
            });
    }
    if (condition == 0)
    {
        return any != events.units.end() && (any->status_flags & 0x20) != 0;
    }
    if (condition == 1)
    {
        return any != events.units.end() && (any->status_flags & 0x20) == 0;
    }
    // 440D4C(mode0) accepts any matching identity except 40h without80h;
    // it does not test HP, death20h, appearance, or alternate-form10h.
    if (condition == 2)
    {
        for (const auto& u : events.units)
        {
            if (int(u.id) == id && (!(u.status_flags & 0x40) || (u.status_flags & 0x80)))
            {
                return true;
            }
        }
        return false;
    }
    if (condition == 3)
    {
        return allied == events.units.end();
    }
    if (condition == 4)
    {
        return allied != events.units.end() && (allied->status_flags & 0x40) && !(allied->status_flags & 0x80);
    }
    if (condition == 5)
    {
        return allied != events.units.end() && (allied->status_flags & 0x80) != 0;
    }
    if (condition == 6)
    {
        return allied != events.units.end() && !(allied->status_flags & 0x40) && (allied->status_flags & 0x80);
    }
    return std::nullopt;
}
}    //namespace s2ne
