#include "events.h"
#include "battle_direction.h"
#include "path_encoding.h"

namespace s2ne
{
auto Events::word(size_t p) const -> unsigned { return bin_.at(p) | (unsigned(bin_.at(p + 1)) << 8); }

auto Events::dword(size_t p) const -> unsigned { return word(p) | (word(p + 2) << 16); }

auto Events::entry(unsigned id) const -> size_t
{
    size_t p = 848 + (id - 1) * 8;
    unsigned value = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        value |= unsigned(pal_.at(p + i)) << (8 * i);
    }
    return value - 11 - (id - 1);
}

auto Events::try_record(size_t event) const -> Result<size_t>
{
    if (event >= event_count())
    {
        return Result<size_t>::failure(make_error("Invalid original event index stage=" + std::to_string(stage) + " event=" + std::to_string(event) + " count=" + std::to_string(event_count())));
    }
    return Result<size_t>::success(events_ + 4 + event * 20);
}

auto Events::record(size_t event) const -> size_t { return try_record(event).value(); }

auto Events::has_opening_dialogue_override(size_t event) const -> bool
{
    return stage == 140 && (event == 0 ? opening_dialogue_override_.size() >= 1 : event == 1 && opening_choice_override_.size() >= 2);
}

auto Events::Unit::flags30() const -> uint32_t { return (runtime_flags30 & 0x00FFFFFFu) | ((status_flags & 255u) << 24); }

auto Events::Unit::set_flags30(uint32_t value) -> void
{
    runtime_flags30 = value;
    status_flags = value >> 24;
}

auto Events::Unit::hostile() const -> bool { return behavior == 2 || behavior == 3 || behavior == 8 || behavior == 9 || behavior == 10; }

auto Events::Unit::controllable() const -> bool { return behavior == 0; }

auto Events::class_for_control(unsigned appearance, bool controllable) const -> unsigned
{
    for (const auto& [player, npc] : npc_classes_)
    {
        if (controllable && appearance == npc) { return player; }
        if (!controllable && appearance == player) { return npc; }
    }
    return appearance;
}

auto Events::Unit::npc_class() const -> bool { return behavior != 0 && behavior != 5 && behavior != 6 && behavior != 7; }

auto Events::Unit::present(unsigned turn) const -> bool { return hp > 0 && first_turn <= int(turn) && (last_turn == 0 || last_turn >= int(turn)); }

auto Events::release_summon_slot(const Unit& unit) -> void
{
    if (!(unit.status_flags & 0x10) || !army_status) { return; }
    auto& slots = (*army_status)[unit.hostile() ? 1 : 0];
    for (unsigned i = 0; i < 11; ++i)
    {
        if ((unsigned(slots[i * 3 + 1]) | unsigned(slots[i * 3 + 2]) << 8) == unit.appearance)
        {
            slots[i * 3] = 0;
            break;
        }
    }
}

auto Events::victory_relationship_increment() const -> int { return int(int8_t(bin_.at(combat_config_ + 0xFB))); }

auto Events::deployment_slots() const -> std::vector<DeploymentSlot>
{
    if (s1_rules) { return {}; }
    if (json_deployment_loaded_)
    {
        return json_deployment_slots_;
    }
    const unsigned source_id = original_stage_id(stage);
    size_t h = entry(1) + 2 + (source_id - 1) * 30, data = entry(1) + dword(h), characters = data + dword(h + 26);
    std::vector<DeploymentSlot> result;
    for (unsigned i = 0; i < bin_.at(h + 8); ++i)
    {
        size_t p = characters + i * 101;
        int behavior = int(int8_t(bin_.at(p + 49)));
        if (behavior == 2 || behavior == 3 || behavior == 8)
        {
            break;
        }
        const int first = int(int8_t(bin_.at(p + 51))), last = int(int8_t(bin_.at(p + 52)));
        const bool arrives = last == 0 ? first == 1 : first <= 1 && last >= 1;
        if (arrives && (behavior == 0 || behavior == 6 || behavior == 7))
        {
            result.push_back({ int(int16_t(word(p + 23))), int(int16_t(word(p + 25))), bin_.at(p + 50), int(int16_t(word(p))), bool(bin_.at(p + 15) & 0x10) });
        }
    }
    return result;
}

auto Events::has_learned_ability(const Unit& unit, unsigned mode, bool suppress_first, bool suppress_second) const -> bool
{
    if (!unit.hostile())
    {
        if (suppress_first)
        {
            if (mode == 1)
            {
                return false;
            }
            if (mode == 3)
            {
                mode = 2;
            }
        }
        if (suppress_second)
        {
            if (mode == 2)
            {
                return false;
            }
            if (mode == 3)
            {
                mode = 1;
            }
        }
    }
    unsigned begin = mode == 2 ? first_ability_count : 0;
    unsigned int end;
    if (mode == 1) { end = first_ability_count; }
    else if (mode == 2) { end = first_ability_count + second_ability_count; }
    else
    {
        end = learned_ability_count;
    }

    for (size_t i = begin; i < std::min(size_t(end), unit.learned.size()); ++i)
    {
        if (unit.learned[i])
        {
            return true;
        }
    }
    return false;
}

auto Events::equipment_special(const Unit& unit, unsigned special) const -> bool
{
    for (unsigned item : unit.equipment)
    {
        if (!item)
        {
            continue;
        }
        size_t p = 2 + size_t(item - 1) * 38;
        if (items_.at(p + 15) == 0 && items_.at(p + 25) == special)
        {
            return true;
        }
    }
    return false;
}

auto Events::action_status_kind(const Unit& unit) const -> int
{
    size_t table = unsigned(kinds_.at(18)) | (unsigned(kinds_.at(19)) << 8) | (unsigned(kinds_.at(20)) << 16) | (unsigned(kinds_.at(21)) << 24);
    return int(int8_t(kinds_.at(table + size_t(unit.appearance - 1) * 37 + 17)));
}

auto Events::action_status_input(const ActionRecord& action, s2ne::ActionStatusInput target) -> s2ne::ActionStatusInput
{
    target.effect = action.fields[17];
    target.chance = action.fields[18];
    target.duration = action.fields[19];
    return target;
}

auto Events::apply_action_record_status(std::span<uint8_t> runtime, const ActionRecord& action, s2ne::ActionStatusInput target) -> s2ne::ActionStatusResult
{
    return s2ne::apply_action_status(runtime, action_status_input(action, target));
}

auto Events::try_action_records(const Unit& unit, bool include_scripted) const -> Result<std::vector<ActionRecord>>
{
    ResourceReader reader(kinds_);
    if (!reader.extent(0, 34))
    {
        return Result<std::vector<ActionRecord>>::failure(reader.error());
    }
    auto kw = [&](size_t p)
    {
        return unsigned(kinds_.at(p)) | (unsigned(kinds_.at(p + 1)) << 8);
    };
    size_t directory = kw(30) + (size_t(kw(32)) << 16);
    unsigned count = kw(22);
    if (!unit.appearance || unit.appearance > count)
    {
        return Result<std::vector<ActionRecord>>::failure(make_error("Invalid original action appearance"));
    }
    size_t p = directory + size_t(unit.appearance - 1) * 4, records = directory + size_t(count) * 4;
    if (!reader.extent(directory, size_t(count) * 4))
    {
        return Result<std::vector<ActionRecord>>::failure(reader.error());
    }
    int first = int(int16_t(kw(p))), length = int(int16_t(kw(p + 2)));
    if (first < 0 || length < 0)
    {
        return Result<std::vector<ActionRecord>>::failure(make_error("Invalid original action directory"));
    }
    if (!reader.extent(records + size_t(first) * 23, size_t(length) * 23))
    {
        return Result<std::vector<ActionRecord>>::failure(reader.error());
    }
    std::vector<ActionRecord> result;
    for (int i = 0; i < length; ++i)
    {
        ActionRecord action{ unsigned(first + i), {} };
        for (size_t n = 0; n < action.fields.size(); ++n)
        {
            action.fields[n] = int(int8_t(kinds_.at(records + size_t(first + i) * 23 + n)));
        }
        if (action.fields[0] == 41 && !include_scripted) { continue; }
        if (dos_rules || (imported_class_base_ && unit.appearance > imported_class_base_))
        {
            const int type = action.fields[0];
            if (type == 2 || type == 3) { continue; }
            if (type == 1 || type == 4)
            {
                action.fields[0] = unit.equipment[0] ? 1 + items_.at(2 + size_t(unit.equipment[0] - 1) * 38 + 14) : 1;
            }
        }
        result.push_back(action);
    }
    return Result<std::vector<ActionRecord>>::success(std::move(result));
}

auto Events::try_script_attack_animation(const Unit& unit) const -> Result<std::optional<unsigned>>
{
    auto actions = try_action_records(unit, true);
    if (!actions) { return Result<std::optional<unsigned>>::failure(actions.error()); }
    for (const auto& action : actions.value())
    {
        if (action.fields[0] == 41)
        {
            if (action.fields[10] < 0) { return Result<std::optional<unsigned>>::failure(make_error("Invalid scripted attack animation")); }
            return Result<std::optional<unsigned>>::success(unsigned(action.fields[10]));
        }
    }
    return Result<std::optional<unsigned>>::success(std::nullopt);
}

auto Events::action_records(const Unit& unit) const -> std::vector<ActionRecord>
{
    auto result = try_action_records(unit);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto Events::action_equipment_allowed(const Unit& unit, const ActionRecord& action) const -> bool
{
    unsigned weapon = unit.equipment[0];
    int type = action.fields[0];
    if (weapon == 83)
    {
        return true;
    }
    if (type == 1)
    {
        return weapon == 0;
    }
    if (type >= 2 && type <= 7)
    {
        return weapon && int(int8_t(items_.at(2 + size_t(weapon - 1) * 38 + 14))) == type - 1;
    }
    return type >= 21;
}

auto Events::expire_army_reveal() -> void
{
    if (!army_modes) { return; }
    for (auto& mode : *army_modes) { mode &= ~uint32_t(1); }
}

auto Events::rebuild_army_modes(unsigned mode) -> void
{
    if (!army_modes) { army_modes = std::array<uint32_t, 2>{}; }
    for (auto& value : *army_modes) { value &= ~uint32_t(0x7E); }
    for (const auto& unit : units)
    {
        if ((unit.status_flags & 0x30) || (mode != 2 && !(unit.status_flags & 0x80))) { continue; }
        auto& value = (*army_modes)[unit.hostile() ? 1 : 0];
        if (unit.abilities & 8) { value |= 2; }
        if (unit.abilities & 0x20000) { value |= 0x10; }
        if (unit.abilities & 0x4000000) { value |= 0x0C; }
        unsigned control = unit.behavior == 1 ? 1 : 0;
        if (unit.action_status_runtime) { control = unsigned(unit.action_status_runtime->at(8)) | (unsigned(unit.action_status_runtime->at(9)) << 8); }
        if (control != 1)
        {
            if (unit.abilities & 0x40000) { value |= 0x20; }
            if (unit.abilities & 0x80000000) { value |= 0x40; }
        }
        for (unsigned item : unit.equipment)
        {
            if (!item) { continue; }
            const size_t p = 2 + size_t(item - 1) * 38;
            if (items_.at(p + 15) || int8_t(items_.at(p + 25)) <= 0) { continue; }
            if (items_.at(p + 25) == 31) { value |= 8; }
            if (items_.at(p + 25) == 58) { value |= 4; }
        }
    }
}

auto Events::relocated_unit(std::span<const Unit> previous, size_t index) const -> Result<size_t>
{
    if (index >= previous.size()) { return Result<size_t>::failure(make_error("Combat participant source index invalid")); }
    const auto& source = previous[index];
    auto matches = [&](const Unit& unit)
    {
        return unit.id == source.id && unit.appearance == source.appearance && unit.hostile() == source.hostile();
    };
    size_t occurrence = 0;
    // 同职业的无名敌兵共享ID；按同阵营中的原有出现次序区分，不能只取首个匹配。
    for (size_t i = 0; i < index; ++i) { occurrence += matches(previous[i]); }
    for (size_t i = 0; i < units.size(); ++i)
    {
        if (!matches(units[i])) { continue; }
        if (!occurrence) { return Result<size_t>::success(i); }
        --occurrence;
    }
    return Result<size_t>::failure(make_error("Combat participant removed or replaced during script"));
}

auto Events::try_adjust_battle_entry_stats() -> Result<bool>
{
    const unsigned source_id = original_stage_id(stage);
    size_t header = entry(1) + 2 + (source_id - 1) * 30;
    if (bin_.at(header + 21) == 3)
    {
        return Result<bool>::success(false);
    }
    unsigned baseline = bin_.at(header + 23), divisor = bin_.at(header + 24);
    if (!baseline || !divisor)
    {
        return Result<bool>::success(false);
    }
    int sum = 0, count = 0;
    bool enemy_context = false;
    for (const auto& unit : units)
    {
        enemy_context = enemy_context || unit.behavior == 2 || unit.behavior == 3 || unit.behavior == 8;
        if (enemy_context)
        {
            break;
        }
        if ((unit.status_flags & 0x80) && !(unit.status_flags & 0x30) && !unit.npc_class())
        {
            auto value = try_combat_value(unit);
            if (!value)
            {
                return Result<bool>::failure(value.error());
            }
            sum += value.value();
            ++count;
        }
    }
    int percentage = s2ne::stage_stat_adjustment(count ? sum / count : sum, baseline, divisor, int(difficulty));
    if (!percentage)
    {
        return Result<bool>::success(false);
    }
    stage_adjustment = percentage;
    enemy_context = false;
    for (auto& unit : units)
    {
        enemy_context = enemy_context || unit.behavior == 2 || unit.behavior == 3 || unit.behavior == 8;
        if (!enemy_context || !(unit.status_flags & 0x80) || (unit.status_flags & 0x30))
        {
            continue;
        }
        std::array<uint8_t, 0x13A> runtime{};
        auto put = [&](size_t p, int value)
        {
            runtime[p] = uint8_t(value);
            runtime[p + 1] = uint8_t(unsigned(value) >> 8);
        };
        auto get = [&](size_t p)
        {
            return int(int16_t(unsigned(runtime[p]) | (unsigned(runtime[p + 1]) << 8)));
        };
        put(0xB7, unit.max_hp);
        put(0x124, unit.hp);
        put(0xB9, unit.max_mp);
        put(0x126, unit.mp);
        put(0xBB, unit.max_st);
        put(0x128, unit.st);
        put(0xC3, unit.attack_limit);
        put(0x134, unit.attack);
        put(0xC5, unit.defense_limit);
        put(0x136, unit.defense);
        put(0xC7, unit.fencing);
        put(0xC9, unit.base_tactics);
        put(0x138, unit.tactics);
        s2ne::adjust_runtime_stats(runtime, percentage);
        unit.max_hp = get(0xB7);
        unit.hp = get(0x124);
        unit.max_mp = get(0xB9);
        unit.mp = get(0x126);
        unit.max_st = get(0xBB);
        unit.st = get(0x128);
        unit.attack_limit = get(0xC3);
        unit.attack = get(0x134);
        unit.defense_limit = get(0xC5);
        unit.defense = get(0x136);
        unit.fencing = get(0xC7);
        unit.base_tactics = get(0xC9);
        unit.tactics = get(0x138);
    }
    return Result<bool>::success(true);
}

auto Events::adjust_battle_entry_stats() -> void
{
    auto result = try_adjust_battle_entry_stats();
    if (!result)
    {
        fatal(result.error());
    }
}

auto Events::try_combat_value(const Unit& unit, int mode, unsigned component) const -> Result<int>
{
    if (component > 4) { return Result<int>::failure(make_error("Original combat value component")); }
    if (mode < 0 || (mode > 2 && (mode < 5 || mode > 8)))
    {
        return Result<int>::failure(make_error("Unsupported original combat value cache mode"));
    }
    if (!unit.appearance || kinds_.size() < 24)
    {
        return Result<int>::failure(make_error("Invalid combat appearance"));
    }
    auto kw = [&](size_t p)
    {
        return unsigned(kinds_.at(p)) | (unsigned(kinds_.at(p + 1)) << 8);
    };
    size_t kind = kw(18) + (size_t(kw(20)) << 16) + size_t(unit.appearance - 1) * 37;
    if (kind > kinds_.size() || kinds_.size() - kind < 37 || combat_config_ > bin_.size() || bin_.size() - combat_config_ < 0xE0)
    {
        return Result<int>::failure(make_error("Invalid combat resource extent"));
    }
    s2ne::CombatValueInput in{};
    if (mode == 1 && !unit.ending_combat_value)
    {
        return Result<int>::failure(make_error("Original runtime132 settlement snapshot unavailable"));
    }
    const int* combatValue;
    if (mode == 2) { combatValue = &(unit.max_hp); }
    else if (mode == 1) { combatValue = &(*unit.ending_combat_value); }
    else
    {
        combatValue = &(unit.hp);
    }

    in.value18 = (*combatValue);
    in.value14 = mode == 2 ? unit.max_sp : unit.sp;
    in.value10 = mode == 2 ? unit.max_mp : unit.mp;
    in.valueC = mode == 2 ? unit.max_st : unit.st;
    in.runtime134 = unit.attack;
    in.runtime136 = unit.defense;
    in.runtime138 = unit.tactics;
    in.runtimeC1 = unit.strikeback;
    in.runtimeBF = unit.base_action_points;
    in.runtimeC7 = unit.fencing;
    for (unsigned i = 0; i < 11; ++i)
    {
        if (unit.learned[i])
        {
            if (i < first_ability_count)
            {
                ++in.learned_first;
            }
            else
            {
                ++in.learned_second;
            }
        }
    }
    in.abilities = unit.abilities;
    in.equipment_18 = equipment_special(unit, 0x18);
    in.kind_multiplier = kinds_.at(kind + 0x21);
    auto config = [&](size_t p)
    {
        return int(int8_t(bin_.at(combat_config_ + p)));
    };
    in.configD6 = config(0xD6);
    in.configD7 = config(0xD7);
    in.configD8 = config(0xD8);
    in.configD9 = config(0xD9);
    in.configDA = config(0xDA);
    in.configDB = config(0xDB);
    in.configDC = config(0xDC);
    in.configDF = config(0xDF);
    if (mode >= 5 || component)
    {
        auto parts = s2ne::try_combat_value_parts(in);
        if (!parts)
        {
            return Result<int>::failure(parts.error());
        }
        return Result<int>::success(parts.value()[component ? component - 1 : size_t(mode - 5)]);
    }
    return s2ne::try_combat_value(in);
}

auto Events::combat_value(const Unit& unit, int mode, unsigned component) const -> int
{
    auto result = try_combat_value(unit, mode, component);
    if (!result)
    {
        fatal(result.error());
    }
    return result.value();
}

auto Events::action_range(const Unit& unit, const ActionRecord& action) const -> ActionRange
{
    ActionRange range{ action.fields[13], action.fields[14], action.fields[22] };
    int type = action.fields[0];
    unsigned weapon = unit.equipment[0];
    if (type >= 1 && type <= 10 && weapon)
    {
        size_t p = 2 + size_t(weapon - 1) * 38;
        int encoded = int(int8_t(items_.at(p + 16)));
        range.maximum = encoded % 10;
        int minimumRange;
        if (encoded == 1) { minimumRange = 1; }
        else if (encoded < 10) { minimumRange = 2; }
        else
        {
            minimumRange = 1;
        }

        range.minimum = minimumRange;
        int shape = int(int8_t(items_.at(p + 30)));
        if (shape > 0)
        {
            range.shape = shape;
        }
    }
    if (range.minimum == 0)
    {
        range.minimum = range.maximum = 1;
    }
    return range;
}

auto Events::maximum_action_range(const Unit& unit) const -> int
{
    int maximum = 0;
    for (const auto& action : action_records(unit))
    {
        if (action_equipment_allowed(unit, action))
        {
            maximum = std::max(maximum, action_range(unit, action).maximum);
        }
    }
    return maximum;
}

auto Events::action_proficiency(const Unit& unit, const ActionRecord& action) const -> unsigned
{
    if (action.fields[0] >= 21) { return unit.special_proficiency; }
    unsigned weapon = unit.equipment[0];
    if (!weapon) { return 0; }
    int type = int(int8_t(items_.at(2 + size_t(weapon - 1) * 38 + 14)));
    return type >= 1 && type <= 6 ? unit.weapon_proficiency[size_t(type - 1)] : 0;
}

auto Events::action_accuracy_bonus(const Unit& unit, const ActionRecord& action) const -> int
{
    int bonus = action.fields[12];
    if (action.fields[0] >= 21)
    {
        return bonus;
    }
    unsigned weapon = unit.equipment[0];
    int accuracy = weapon ? int(int8_t(items_.at(2 + size_t(weapon - 1) * 38 + 19))) : 90;
    return bonus * accuracy / 100;
}

auto Events::action_effect_code(const Unit& unit, const ActionRecord& action) const -> int
{
    unsigned weapon = unit.equipment[0];
    if (action.fields[0] >= 1 && action.fields[0] <= 7 && weapon)
    {
        int count = int(int8_t(items_.at(2 + size_t(weapon - 1) * 38 + 28)));
        if (count > 0)
        {
            return count;
        }
    }
    return action.fields[20];
}

auto Events::action_impact_sound(const Unit& unit, const ActionRecord& action) const -> unsigned
{
    const unsigned weapon = unit.equipment[0];
    if (action.fields[0] >= 1 && action.fields[0] <= 7 && weapon)
    {
        const auto sound = items_.at(2 + size_t(weapon - 1) * 38 + 29);
        if (sound) { return sound; }
    }
    return uint8_t(action.fields[21]);
}

auto Events::action_effect(const ActionRecord& action, int code) -> ActionEffect
{
    constexpr std::array<unsigned, 9> resources{ 43, 59, 75, 91, 107, 123, 124, 125, 126 };
    if (code < 1 || code > 9)
    {
        return {};
    }
    int sound = code == 5 ? 127 : int(int16_t(uint16_t(uint8_t(action.fields[15])) | (uint16_t(uint8_t(action.fields[16])) << 8)));
    return { resources[size_t(code - 1)], code >= 6 && code <= 8 ? 2u : 1u, sound };
}

auto Events::effect_initial_direction(int source_x, int source_y, int target_x, int target_y, unsigned mode) -> unsigned
{
    if (mode == 2)
    {
        return 0;
    }
    if (source_x == target_x)
    {
        return source_y > target_y ? 0 : 8;
    }
    if (source_y == target_y)
    {
        return source_x > target_x ? 12 : 4;
    }
    int dx = source_x - target_x, dy = source_y - target_y;
    int slope = (dy < 0 ? -dy : dy) * 100 / (dx < 0 ? -dx : dx);
    if (slope < 7)
    {
        return source_x < target_x ? 4 : 12;
    }
    if (slope >= 350)
    {
        return source_y > target_y ? 0 : 8;
    }
    int offset;
    if (slope < 30) { offset = 3; }
    else if (slope < 83) { offset = 2; }
    else
    {
        offset = 1;
    }

    if (source_x < target_x)
    {
        return source_y > target_y ? offset : 8 - offset;
    }
    return source_y > target_y ? 16 - offset : 8 + offset;
}

auto Events::effect_flight(int source_x, int source_y, int target_x, int target_y, unsigned mode) -> EffectFlight
{
    EffectFlight flight{ source_x + 32, source_y - 32, target_x + 32, target_y - 32 };
    int flightAxis;
    if (source_x == target_x) { flightAxis = 1; }
    else if (source_y == target_y) { flightAxis = 2; }
    else
    {
        flightAxis = 3;
    }

    flight.axis = flightAxis;
    if (flight.axis == 3)
    {
        int dx = source_x - target_x, dy = source_y - target_y;
        flight.slope = (dy < 0 ? -dy : dy) * 100 / (dx < 0 ? -dx : dx);
    }
    unsigned orientation = mode == 2 ? 0 : effect_initial_direction(source_x, source_y, target_x, target_y, mode) + 1;
    if (orientation > 9)
    {
        flight.source_x -= 32;
    }
    else if (orientation == 9)
    {
        flight.source_y += 48;
    }
    flight.direction = mode == 2 ? 0 : orientation - 1;
    flight.x = flight.source_x;
    flight.y = flight.source_y;
    // The original reclassifies after the directional source offset, without a second decrement.
    if (flight.axis == 3)
    {
        if (flight.source_x == flight.target_x)
        {
            flight.axis = 1;
            if (mode == 1)
            {
                flight.direction = flight.source_y > flight.target_y ? 1 : 9;
            }
        }
        else if (flight.source_y == flight.target_y)
        {
            flight.axis = 2;
            if (mode == 1)
            {
                flight.direction = flight.source_x > flight.target_x ? 13 : 5;
            }
        }
    }
    return flight;
}

auto Events::advance_effect_flight(EffectFlight& f) -> bool
{
    if (f.x == f.target_x && f.y == f.target_y)
    {
        return false;
    }
    int dx = f.target_x - f.x, dy = f.target_y - f.y;
    if (f.axis == 1)
    {
        if ((dy < 0 ? -dy : dy) <= 32)
        {
            f.x = f.target_x;
            f.y = f.target_y;
        }
        else
        {
            f.y += dy < 0 ? -32 : 32;
        }
    }
    else if (f.axis == 2)
    {
        if ((dx < 0 ? -dx : dx) <= 32)
        {
            f.x = f.target_x;
            f.y = f.target_y;
        }
        else
        {
            f.x += dx < 0 ? -32 : 32;
        }
    }
    else if (dx * dx + dy * dy < 64)
    {
        f.x = f.target_x;
        f.y = f.target_y;
    }
    else if (f.slope > 50)
    {
        f.y += dy < 0 ? -16 : 16;
        f.x = f.source_x + (f.target_x - f.source_x) * (f.y - f.source_y) / (f.target_y - f.source_y);
    }
    else
    {
        f.x += dx < 0 ? -16 : 16;
        f.y = f.source_y + (f.target_y - f.source_y) * (f.x - f.source_x) / (f.target_x - f.source_x);
    }
    return true;
}

auto Events::try_skill_class_masks(const Unit& unit) const -> Result<std::array<unsigned, 2>>
{
    ResourceReader reader(kinds_);
    if (!reader.extent(0, 24))
    {
        return Result<std::array<unsigned, 2>>::failure(reader.error());
    }
    auto kw = [&](size_t p)
    {
        return unsigned(kinds_.at(p)) | (unsigned(kinds_.at(p + 1)) << 8);
    };
    if (!unit.appearance)
    {
        return Result<std::array<unsigned, 2>>::failure(make_error("Missing skill class identity"));
    }
    size_t kind = kw(18) + (size_t(kw(20)) << 16) + size_t(unit.appearance - 1) * 37;
    if (!reader.extent(kind, 37))
    {
        return Result<std::array<unsigned, 2>>::failure(reader.error());
    }
    return Result<std::array<unsigned, 2>>::success({ kw(kind + 0x16), kw(kind + 0x18) });
}

auto Events::skill_class_masks(const Unit& unit) const -> std::array<unsigned, 2>
{
    auto result = try_skill_class_masks(unit);
    if (!result)
    {
        fatal(result.error());
    }
    return result.value();
}

auto Events::equipment_evasion(const Unit& unit) const -> int
{
    int value = 0;
    for (unsigned item : unit.equipment)
    {
        if (item)
        {
            value += int(int8_t(items_.at(2 + size_t(item - 1) * 38 + 23)));
        }
    }
    return value;
}

auto Events::equipment_accuracy(const Unit& unit) const -> int
{
    int value = 0;
    for (unsigned item : unit.equipment)
    {
        if (item)
        {
            value += int(int8_t(items_.at(2 + size_t(item - 1) * 38 + 20)));
        }
    }
    return value;
}

auto Events::try_class_matchup(const Unit& attacker, const Unit& defender) const -> Result<int>
{
    if (imported_class_base_ && (attacker.appearance > imported_class_base_ || defender.appearance > imported_class_base_))
    {
        if (attacker.appearance <= imported_class_base_ || defender.appearance <= imported_class_base_)
        {
            return Result<int>::failure(make_error("Class matchup across imported rulesets is not defined"));
        }
        ResourceReader reader(kinds_);
        const unsigned classes = reader.number(22);
        const size_t records = reader.number(18, 4);
        if (!attacker.appearance || !defender.appearance || attacker.appearance > classes || defender.appearance > classes
            || !reader.extent(records, size_t(classes) * 37))
        {
            return Result<int>::failure(make_error("Invalid imported matchup appearance"));
        }
        const unsigned a = kinds_.at(records + size_t(attacker.appearance - 1) * 37 + 17);
        const unsigned d = kinds_.at(records + size_t(defender.appearance - 1) * 37 + 17);
        if (!a || !d || a > imported_category_count_ || d > imported_category_count_)
        {
            return Result<int>::failure(make_error("Invalid imported class matchup category"));
        }
        return Result<int>::success(int(int8_t(imported_class_matchup_.at(size_t(a - 1) * imported_category_count_ + d - 1))));
    }
    ResourceReader reader(kinds_);
    if (!reader.extent(0, 30))
    {
        return Result<int>::failure(reader.error());
    }
    auto kw = [&](size_t p)
    {
        return unsigned(kinds_.at(p)) | (unsigned(kinds_.at(p + 1)) << 8);
    };
    size_t records = kw(18) + (size_t(kw(20)) << 16), matrix = kw(24) + (size_t(kw(26)) << 16);
    unsigned count = kw(28);
    if (!attacker.appearance || !defender.appearance)
    {
        return Result<int>::failure(make_error("Invalid original matchup appearance"));
    }
    if (!reader.extent(records + size_t(attacker.appearance - 1) * 37, 37) || !reader.extent(records + size_t(defender.appearance - 1) * 37, 37) || !reader.extent(matrix, size_t(count) * count))
    {
        return Result<int>::failure(reader.error());
    }
    int a = int(int8_t(kinds_.at(records + size_t(attacker.appearance - 1) * 37 + 17)));
    int d = int(int8_t(kinds_.at(records + size_t(defender.appearance - 1) * 37 + 17)));
    if (a < 1 || d < 1 || unsigned(a) > count || unsigned(d) > count)
    {
        return Result<int>::failure(make_error("Invalid original class matchup index"));
    }
    return Result<int>::success(int(int8_t(kinds_.at(matrix + size_t(a - 1) * count + unsigned(d - 1)))));
}

auto Events::class_matchup(const Unit& attacker, const Unit& defender) const -> int
{
    auto result = try_class_matchup(attacker, defender);
    if (!result)
    {
        fatal(result.error());
    }
    return result.value();
}

auto Events::movement_class(const Unit& unit) const -> unsigned
{
    if (unit.movement_type == 7 || (unit.status3c & 2))
    {
        return 1;
    }
    if (unit.movement_type == 8 || equipment_special(unit, 15))
    {
        return 2;
    }
    if (unit.movement_type == 6)
    {
        return 3;
    }
    if ((unit.status3c & 1) || equipment_special(unit, 17))
    {
        return 4;
    }
    if (unit.status_flags & 4)
    {
        return 5;
    }
    return 0;
}

auto Events::skill_target_class(const Unit& unit, unsigned status3c) const -> unsigned
{
    const int kind = unit.movement_type;
    if (kind == 7 || (status3c & 2)) { return 1; }
    if (kind == 8 || equipment_special(unit, 15)) { return 2; }
    if (kind == 6) { return 3; }
    if ((status3c & 1) || equipment_special(unit, 17)) { return 4; }
    if (unit.status_flags & 4) { return 5; }
    return 0;
}

auto Events::create(const std::filesystem::path& root, unsigned level) -> Result<Events>
{
    if (level < 1 || level > 5)
    {
        return Result<Events>::failure(make_error("Invalid new-game difficulty"));
    }
    Events result;
    result.root_ = root;
    result.difficulty = level;
    for (auto pair : { std::pair{ &result.bin_, "SUPERSP.BIN" }, std::pair{ &result.pal_, "SUPERSP.PAL" }, std::pair{ &result.kinds_, "KINDSP.BIN" }, std::pair{ &result.items_, "ITEMSP.BIN" } })
    {
        auto bytes = read_shared_resource(root / pair.second);
        if (!bytes)
        {
            return Result<Events>::failure(bytes.error());
        }
        *pair.first = std::move(bytes).value();
    }
    ResourceReader pal(result.pal_), bin(result.bin_), kinds(result.kinds_), items(result.items_);
    auto entry = [&](unsigned id) -> size_t
    {
        unsigned value = pal.number(848 + (id - 1) * 8, 4), base = 11 + (id - 1);
        if (value < base)
        {
            pal.reject("Invalid original BIN address");
            return 0;
        }
        return value - base;
    };
    size_t config = entry(10);
    config += 2 + 4 * bin.number(config);
    config += 2 + bin.number(config);
    config += 2;
    size_t ability = entry(2);
    size_t stages = entry(1);
    if (!pal)
    {
        return Result<Events>::failure(pal.error());
    }
    if (!bin.extent(config, 0x101) || !bin.extent(ability, 9) || !bin.extent(stages, 2))
    {
        return Result<Events>::failure(bin.error());
    }
    result.combat_config_ = config;
    result.proficiency_difficulty_scale_ = int(int8_t(result.bin_[config + 0xE0]));
    result.learned_ability_count = result.bin_[ability + 1];
    result.first_ability_count = result.bin_[ability + 2];
    result.second_ability_count = result.bin_[ability + 3];
    if (result.learned_ability_count > 11 || result.first_ability_count + result.second_ability_count > 11)
    {
        return Result<Events>::failure(make_error("Invalid learned ability count"));
    }
    if (!bin.extent(ability + 9, result.learned_ability_count * 2))
    {
        return Result<Events>::failure(bin.error());
    }
    size_t records = ability + 9 + result.learned_ability_count * 2;
    unsigned abilities = 0;
    for (unsigned group = 0; group < result.learned_ability_count; ++group)
    {
        abilities += result.bin_[ability + 10 + group * 2];
    }
    if (!bin.extent(records, size_t(abilities) * 37))
    {
        return Result<Events>::failure(bin.error());
    }
    unsigned kind_count = kinds.number(22);
    const auto manifest = root / "content.json";
    if (std::filesystem::exists(manifest))
    {
        std::ifstream input(manifest);
        const auto content = nlohmann::json::parse(input, nullptr, false);
        if (!content.is_object()) { return Result<Events>::failure(make_error("Invalid content manifest")); }
        if (content.contains("name") && !content["name"].is_string()) { return Result<Events>::failure(make_error("Invalid content manifest name")); }
        const auto name = content.value("name", std::string{});
        result.dr_rules = name == "DR";
        result.s1_rules = name == "S1";
        if (result.s1_rules)
        {
            if (!content.contains("entry_stage") || !content.at("entry_stage").is_number_unsigned()
                || content.at("entry_stage").get<uint64_t>() < 1 || content.at("entry_stage").get<uint64_t>() > 52)
            {
                return Result<Events>::failure(make_error("Invalid S1 entry stage"));
            }
            result.stage = content.at("entry_stage").get<unsigned>();
            if (const auto last = content.find("preview_last_stage"); last != content.end())
            {
                if (!last->is_number_unsigned() || last->get<uint64_t>() < result.stage || last->get<uint64_t>() > 52)
                {
                    return Result<Events>::failure(make_error("Invalid S1 preview end stage"));
                }
                result.s1_preview_last_stage = last->get<unsigned>();
            }
        }
        if (content.contains("npc_classes"))
        {
            const auto& mapping = content.at("npc_classes");
            if (!mapping.is_object()) { return Result<Events>::failure(make_error("Invalid NPC class mapping")); }
            std::vector<unsigned> sources, targets;
            for (const auto& [key, value] : mapping.items())
            {
                unsigned source = 0;
                for (const char digit : key)
                {
                    if (digit < '0' || digit > '9' || source > 6553) { return Result<Events>::failure(make_error("Invalid NPC class source")); }
                    source = source * 10 + unsigned(digit - '0');
                }
                if (!source || source > 252 || source > kind_count || !value.is_number_unsigned() || value.get<uint64_t>() > kind_count || value.get<unsigned>() <= 252)
                {
                    return Result<Events>::failure(make_error("Invalid NPC class target"));
                }
                const unsigned target = value.get<unsigned>();
                if (std::find(targets.begin(), targets.end(), target) != targets.end()) { return Result<Events>::failure(make_error("Duplicate NPC class target")); }
                sources.push_back(source);
                targets.push_back(target);
                result.npc_classes_.emplace_back(source, target);
            }
            for (const auto target : targets)
            {
                if (std::find(sources.begin(), sources.end(), target) != sources.end()) { return Result<Events>::failure(make_error("Overlapping NPC class mapping")); }
            }
        }
    }
    size_t kind_base = kinds.number(18, 4), action_base = kinds.number(30, 4);
    if (!kinds.extent(kind_base, size_t(kind_count) * 37) || !kinds.extent(action_base, size_t(kind_count) * 4))
    {
        return Result<Events>::failure(kinds.error());
    }
    for (unsigned i = 0; i < kind_count; ++i)
    {
        int first = int(int16_t(kinds.number(action_base + i * 4))), count = int(int16_t(kinds.number(action_base + i * 4 + 2)));
        if (first < 0 || count < 0 || !kinds.extent(action_base + size_t(kind_count) * 4 + size_t(std::max(first, 0)) * 23, size_t(std::max(count, 0)) * 23))
        {
            return Result<Events>::failure(make_error("Invalid class action directory"));
        }
    }
    unsigned item_count = items.number(0);
    if (!items.extent(2, size_t(item_count) * 38))
    {
        return Result<Events>::failure(items.error());
    }
    for (size_t i = 0; i < result.battle_config.size(); ++i)
    {
        result.battle_config[i] = int(int8_t(result.bin_[config + 0xE8 + i]));
    }
    if (!result.s1_rules) { result.stage = result.bin_[config + 0x100]; }
    result.first_stage = result.bin_[config + 0xFE];
    result.alternate_stage = result.bin_[config + 0xFF];
    auto loaded = result.try_load_stage(result.stage);
    if (!loaded)
    {
        return Result<Events>::failure(loaded.error());
    }
    return Result<Events>::success(std::move(result));
}

Events::Events(const std::filesystem::path& root, unsigned level)
{
    auto result = create(root, level);
    if (!result)
    {
        fatal(result.error());
    }
    *this = std::move(result).value();
}

auto Events::try_load_stage(unsigned id) -> Result<bool>
{
    const auto manifest = root_ / "content.json";
    if (id != 140 && std::filesystem::exists(manifest))
    {
        std::ifstream input(manifest);
        const auto content = nlohmann::json::parse(input, nullptr, false);
        if (!content.is_object()) { return Result<bool>::failure(make_error("Invalid content manifest")); }
        if (content.contains("victory_script_statistic_increment"))
        {
            const auto& value = content.at("victory_script_statistic_increment");
            if (!value.is_number_integer() || value < -128 || value > 127)
            {
                return Result<bool>::failure(make_error("Invalid victory script statistic increment"));
            }
            victory_script_statistic_increment = value.get<int>();
        }
        if (content.contains("available_stages"))
        {
            const auto& stages = content.at("available_stages");
            if (!stages.is_array()) { return Result<bool>::failure(make_error("Invalid available stage list")); }
            if (std::find(stages.begin(), stages.end(), id) == stages.end())
            {
                return Result<bool>::failure(make_error("Stage content unavailable: " + std::to_string(id)));
            }
        }
    }
    if (is_fourth_stage(id)) { return Result<bool>::failure(make_error("Fourth-campaign roster and resource registration is not yet available")); }
    if (id > 400) { return Result<bool>::failure(make_error("Invalid campaign stage ID")); }
    if (json_stage_loaded_ && stage == id)
    {
        return Result<bool>::success(false);
    }
    if (id >= 201)
    {
        auto candidate = *this;
        candidate.load_stage_validated(id);
        auto json = candidate.try_load_stage_json(id);
        if (!json)
        {
            return Result<bool>::failure(json.error());
        }
        using std::swap;
        swap(*this, candidate);
        return Result<bool>::success(true);
    }
    const unsigned source_id = original_stage_id(id);
    ResourceReader bin(bin_), pal(pal_), kinds(kinds_), items(items_);
    unsigned raw = pal.number(848, 4);
    if (!pal)
    {
        return Result<bool>::failure(pal.error());
    }
    if (raw < 11)
    {
        return Result<bool>::failure(make_error("Invalid stage table address"));
    }
    size_t table = raw - 11;
    unsigned count = bin.number(table);
    if (!source_id || source_id > count)
    {
        return Result<bool>::failure(make_error("Invalid original stage ID"));
    }
    size_t header = table + 2 + size_t(source_id - 1) * 30;
    if (!bin.extent(header, 30))
    {
        return Result<bool>::failure(bin.error());
    }
    size_t data = table + bin.number(header, 4), length = bin.number(header + 4, 4);
    if (!bin.extent(data, length))
    {
        return Result<bool>::failure(bin.error());
    }
    size_t end = data + length;
    unsigned sections = bin.number(header + 25, 1);
    size_t cursor = data + sections * 4;
    if (cursor > end || !bin.extent(data, sections * 4))
    {
        return Result<bool>::failure(make_error("Invalid stage section directory"));
    }
    for (unsigned i = 0; i < sections; ++i)
    {
        unsigned type = bin.number(data + i * 4), n = bin.number(data + i * 4 + 2);
        if (cursor > end || size_t(n) * 2 > end - cursor)
        {
            return Result<bool>::failure(make_error("Truncated stage section"));
        }
        if (type == 5 && (n % 4 || n / 4 > 20))
        {
            return Result<bool>::failure(make_error("Invalid dynamic chain section"));
        }
        cursor += size_t(n) * 2;
    }
    size_t characters = data + bin.number(header + 26, 4);
    unsigned units = bin.number(header + 8, 1);
    if (characters > end || size_t(units) * 101 > end - characters)
    {
        return Result<bool>::failure(make_error("Truncated stage characters"));
    }
    unsigned kind_count = kinds.number(22), item_count = items.number(0);
    for (unsigned i = 0; i < units; ++i)
    {
        size_t unit = characters + i * 101;
        unsigned appearance = bin.number(unit + 16);
        if (!appearance || appearance > kind_count)
        {
            return Result<bool>::failure(make_error("Invalid stage class"));
        }
        for (unsigned j = 0; j < 6; ++j)
        {
            unsigned item = bin.number(unit + 63 + j * 2);
            if (item > item_count)
            {
                return Result<bool>::failure(make_error("Invalid original equipment ID"));
            }
            if (item)
            {
                unsigned type = items.number(2 + size_t(item - 1) * 38 + 14, 1);
                if (type < 1 || type > 12)
                {
                    return Result<bool>::failure(make_error("Invalid original equipment type"));
                }
            }
        }
    }
    size_t text = characters + size_t(units) * 101;
    if (text > end || end - text < 14)
    {
        return Result<bool>::failure(make_error("Truncated stage text header"));
    }
    size_t bytes = 0;
    for (unsigned i : { 0u, 2u, 4u, 6u })
    {
        bytes += bin.number(text + i);
    }
    for (unsigned i : { 8u, 10u, 12u })
    {
        bytes += size_t(bin.number(text + i)) * 2;
    }
    size_t events = text + 14 + bytes;
    if (events > end || end - events < 4)
    {
        return Result<bool>::failure(make_error("Invalid stage event directory"));
    }
    if (size_t(bin.number(events)) * 20 > end - events - 4 || bin.number(events + 2) > end - events - 4)
    {
        return Result<bool>::failure(make_error("Invalid stage event table"));
    }
    if (!bin)
    {
        return Result<bool>::failure(bin.error());
    }
    if (!kinds)
    {
        return Result<bool>::failure(kinds.error());
    }
    if (!items)
    {
        return Result<bool>::failure(items.error());
    }
    auto candidate = *this;
    candidate.load_stage_validated(id);
    const auto inventory_path = root_ / "inventory" / ("stage-" + std::to_string(id) + ".json");
    if (s1_rules)
    {
        for (const auto& unit : candidate.units)
        {
            if (std::ranges::any_of(unit.initial_status, [&](unsigned item)
                    {
                        return item > items.number(0);
                    }))
            {
                return Result<bool>::failure(make_error("Invalid S1 drop item in stage " + std::to_string(id)));
            }
        }
    }
    else if (dr_rules && id != 140)
    {
        for (auto& unit : candidate.units)
        {
            auto& slots = unit.carried_items.emplace();
            for (size_t j = 0; j < slots.size(); ++j)
            {
                if (unit.initial_status[j] > items.number(0))
                {
                    return Result<bool>::failure(make_error("Invalid converted carried inventory item in stage " + std::to_string(id)));
                }
                slots[j] = uint16_t(unit.initial_status[j]);
            }
        }
    }
    else if (std::filesystem::exists(inventory_path))
    {
        std::ifstream input(inventory_path);
        const auto inventory = nlohmann::json::parse(input, nullptr, false);
        if (!inventory.is_array() || inventory.size() != candidate.units.size())
        {
            return Result<bool>::failure(make_error("Invalid stage carried inventory table"));
        }
        for (size_t i = 0; i < candidate.units.size(); ++i)
        {
            const auto& slots = inventory.at(i);
            if (!slots.is_array() || slots.size() != 4) { return Result<bool>::failure(make_error("Invalid stage carried inventory slots")); }
            std::array<uint16_t, 4> values{};
            for (size_t j = 0; j < values.size(); ++j)
            {
                if (!slots.at(j).is_number_unsigned() || slots.at(j).get<uint64_t>() > items.number(0))
                {
                    return Result<bool>::failure(make_error("Invalid stage carried inventory item"));
                }
                values[j] = slots.at(j).get<uint16_t>();
            }
            candidate.units[i].carried_items = values;
            std::copy(values.begin(), values.end(), candidate.units[i].initial_status.begin());
        }
    }
    auto json = candidate.try_load_stage_json(id);
    if (!json)
    {
        return Result<bool>::failure(json.error());
    }
    using std::swap;
    swap(*this, candidate);
    return Result<bool>::success(true);
}

auto Events::load_stage(unsigned id) -> void
{
    auto result = try_load_stage(id);
    if (!result)
    {
        fatal(result.error());
    }
}

auto Events::load_stage_validated(unsigned id) -> void
{
    const unsigned source_id = original_stage_id(id);
    event_types_.clear();
    json_event_turns_.clear();
    json_event_flags_.clear();
    json_event_conditions_.clear();
    json_event_completion_flags_.clear();
    json_event_operands_.clear();
    json_line_overrides_.clear();
    json_event_overrides_.clear();
    json_deployment_slots_.clear();
    json_deployment_loaded_ = false;
    json_stage_loaded_ = false;
    fantasy_stage = 0;
    interbattle_town_id = 0;
    stage_adjustment = 0;
    size_t table = entry(1);
    if (!source_id || source_id > word(table))
    {
        fatal("Invalid original stage ID");
    }
    size_t header = table + 2 + (source_id - 1) * 30;
    size_t data = table + dword(header);
    size_t end = data + dword(header + 4);
    if (end > bin_.size() || end < data)
    {
        fatal("Truncated original stage");
    }
    map_id = bin_.at(header + 9);
    stage_music = bin_.at(header + 10);
    // 426EFC reads type-5 words from the stage's initial type/count directory.
    dynamic_object_chains.clear();
    unsigned section_count = bin_.at(header + 25);
    size_t section_data = data + section_count * 4;
    for (unsigned i = 0; i < section_count; ++i)
    {
        unsigned type = word(data + i * 4), count = word(data + i * 4 + 2);
        if (section_data > end || size_t(count) * 2 > end - section_data)
        {
            fatal("Truncated original stage section");
        }
        if (type == 5)
        {
            if (count / 4 > 20 || count % 4)
            {
                fatal("Invalid original dynamic object chains");
            }
            for (unsigned j = 0; j < count; j += 4)
            {
                dynamic_object_chains.push_back({ word(section_data + j * 2), word(section_data + (j + 1) * 2), word(section_data + (j + 2) * 2), word(section_data + (j + 3) * 2) });
            }
            break;
        }
        section_data += count * 2;
    }
    // 427016 sets these persistent flags when the stage header enables them.
    for (unsigned i = 0; i < 3; ++i)
    {
        if (bin_.at(header + 18 + i))
        {
            flags[i] = 1;
        }
    }
    units.clear();
    size_t characters = data + dword(header + 26);
    bool enemy_context = false;
    for (unsigned i = 0; i < bin_.at(header + 8); ++i)
    {
        size_t p = characters + i * 101;
        Unit unit{ word(p), word(p + 16), int(int16_t(word(p + 23))), int(int16_t(word(p + 25))), {} };
        unit.behavior = int(int8_t(bin_.at(p + 49)));
        unit.appearance = class_for_control(unit.appearance, unit.controllable());
        // sub_4443B3 expands these signed words into runtime +124h..+136h.
        auto stat = [&](size_t offset)
        {
            return int(int16_t(word(p + offset)));
        };
        unit.hp = unit.max_hp = stat(27);
        unit.mp = unit.max_mp = stat(29);
        unit.st = unit.max_st = stat(31);
        unit.sp = unit.max_sp = stat(33);
        unit.strikeback = stat(35);
        unit.attack = unit.attack_limit = stat(37);
        unit.defense = unit.defense_limit = stat(39);
        unit.fencing = stat(41);
        unit.base_tactics = unit.tactics = stat(43);
        unit.level = stat(18);
        if (!unit.level)
        {
            unit.level = 1;
        }
        unit.allegiance_tag = bin_.at(p + 15) & 15;
        unit.persistent_role6 = int(int8_t(bin_.at(p + 21)));
        unit.physical_kill_xp = word(p + 53);
        for (unsigned j = 0; j < 4; ++j)
        {
            unit.initial_status[j] = word(p + 55 + j * 2);
        }
        for (unsigned j = 0; j < 11; ++j)
        {
            unit.learned[j] = word(p + 79 + j * 2);
        }
        if (dr_rules && id >= 1 && id <= 103)
        {
            // DR stage records use original group/slot coordinates; the combat engine uses NE records.
            struct Remap
            {
                unsigned dr_group, dr_slot, ne_group, ne_slot;
            };
            constexpr Remap replacements[]{
                { 1, 4, 3, 9 },     // 裂地術 -> 裂地術 (29)
                { 2, 4, 2, 7 },     // 降低防禦 -> 毒擊 (17, reduces attack and defense)
                { 2, 8, 2, 9 },     // 核融爆 -> 黑暗漩渦 (19, ordinary caster-centered damage)
                { 3, 9, 6, 7 },     // 狂雷怒濤 -> 連環閃電 (59, ordinary lightning damage)
                { 4, 8, 3, 11 },    // 冰柱漩渦 -> 寒冰風暴 (31, ordinary area damage)
                { 5, 8, 2, 8 },     // 吸血大法 -> 吸血大法 (18)
                { 5, 9, 2, 9 },     // 黑暗漩渦 -> 黑暗漩渦 (19)
                { 8, 3, 4, 4 },     // 金蠶蠱 -> 金蠶蠱 (36)
                { 8, 6, 4, 8 },     // 傀儡血咒 -> 傀儡血咒 (40)
            };
            const auto source = unit.learned;
            for (auto r : replacements) { unit.learned[r.dr_group - 1] &= ~(1u << (r.dr_slot - 1)); }
            for (auto r : replacements)
            {
                if (source[r.dr_group - 1] & (1u << (r.dr_slot - 1))) { unit.learned[r.ne_group - 1] |= 1u << (r.ne_slot - 1); }
            }
            if (source != unit.learned) { unit.legacy_dr_learned = source; }
        }
        // 463914 locates the 37-byte ability records after the two-byte group directory.
        size_t ability_header = entry(2), ability_record = ability_header + 9 + learned_ability_count * 2;
        unsigned ability_index = 0;
        for (unsigned group = 0; group < learned_ability_count; ++group)
        {
            unsigned count = bin_.at(ability_header + 10 + group * 2);
            for (unsigned bit = 0; bit < count; ++bit, ++ability_index)
            {
                if (!(unit.learned[group] & (1u << (bit & 31))))
                {
                    continue;
                }
                int threshold = int(int16_t(word(ability_record + size_t(ability_index) * 37 + 15)));
                if (int(unit.learned_proficiency[group] / 10) < threshold)
                {
                    unit.learned_proficiency[group] = unsigned(uint16_t(threshold * 10));
                }
            }
        }
        unit.abilities = dword(p + 75);
        auto kw = [&](size_t q)
        {
            return unsigned(kinds_.at(q)) | (unsigned(kinds_.at(q + 1)) << 8);
        };
        size_t kind = kw(18) + (size_t(kw(20)) << 16) + (unit.appearance - 1) * 37;
        unit.experience_threshold = kw(kind + 14);
        unit.movement_type = int(int8_t(kinds_.at(kind + 18)));
        unit.kind_attribute = stat(45) != 0 ? bin_.at(p + 45) : kinds_.at(kind + 26);
        unit.base_action_points = stat(47) > 0 ? stat(47) : int(int8_t(kinds_.at(kind + 21)));
        unit.action_points = unit.max_action_points = unit.base_action_points;
        for (size_t j = kind; j < kind + 13 && kinds_.at(j); ++j)
        {
            unit.profession.push_back(kinds_.at(j));
        }
        unit.portrait = unit.id > 0 && unit.id < 200 ? unit.id : kinds_.at(kind + 13);
        unit.abilities |= kinds_.at(kind + 19) ? uint32_t(1) << ((kinds_.at(kind + 19) - 1) & 31) : 0;
        auto iw = [&](size_t q)
        {
            return unsigned(items_.at(q)) | (unsigned(items_.at(q + 1)) << 8);
        };
        // 4447E5: six source items are distributed by item type, not source slot.
        for (unsigned j = 0; j < 6; ++j)
        {
            unsigned item = word(p + 63 + j * 2);
            if (!item)
            {
                continue;
            }
            if (item > iw(0))
            {
                fatal("Invalid original equipment ID");
            }
            int type = int(int8_t(items_.at(2 + (item - 1) * 38 + 14)));
            if (type >= 1 && type <= 6)
            {
                unit.equipment[0] = item;
            }
            else if (type >= 7 && type <= 11)
            {
                unit.equipment[type - 6] = item;
            }
            else if (type != 12)
            {
                fatal("Invalid original equipment type");
            }
        }
        // 44CD68/44CDB7: preserve the original asymmetric cap operands.
        auto wrap = [](int v)
        {
            return int(int16_t(uint16_t(v)));
        };
        for (unsigned item : unit.equipment)
        {
            if (!item)
            {
                continue;
            }
            size_t q = 2 + (item - 1) * 38;
            int delta = int(int16_t(iw(q + 17)));
            if (unit.attack + delta > 999)
            {
                delta = 999 - unit.attack;
            }
            unit.attack = wrap(unit.attack + delta);
            unit.attack_limit = wrap(unit.attack_limit + delta);
            unit.equipment_stat_deltas[0] = wrap(unit.equipment_stat_deltas[0] + delta);
            delta = int(int8_t(items_.at(q + 21)));
            if (unit.defense + delta > 999)
            {
                delta = 999 - unit.defense;
            }
            unit.defense = wrap(unit.defense + delta);
            unit.defense_limit = wrap(unit.defense_limit + delta);
            unit.equipment_stat_deltas[1] = wrap(unit.equipment_stat_deltas[1] + delta);
            delta = int(int8_t(items_.at(q + 22)));
            if (unit.sp + delta > 999)
            {
                delta = 999 - unit.sp;
            }
            unit.sp = wrap(unit.sp + delta);
            unit.max_sp = wrap(unit.max_sp + delta);
            unit.equipment_stat_deltas[2] = wrap(unit.equipment_stat_deltas[2] + delta);
            delta = int(int8_t(items_.at(q + 24)));
            if (unit.base_action_points + delta > 110)
            {
                delta = 999 - unit.base_action_points;
            }
            unit.action_points = wrap(unit.action_points + delta);
            if (unit.action_points < 0)
            {
                unit.action_points = 0;
            }
            unit.max_action_points = wrap(unit.max_action_points + delta);
            if (unit.max_action_points < 0)
            {
                unit.max_action_points = 0;
            }
            unit.base_action_points = wrap(unit.base_action_points + delta);
            unit.equipment_stat_deltas[3] = wrap(unit.equipment_stat_deltas[3] + delta);
        }
        unit.behavior = int(int8_t(bin_.at(p + 49)));
        unit.ai_role10 = int(int8_t(bin_.at(p + 20)));
        unsigned int roleSelector;
        if (unit.behavior == 3 || unit.behavior == 9) { roleSelector = 1u; }
        else if (unit.behavior == 8 || unit.behavior == 10) { roleSelector = 2u; }
        else
        {
            roleSelector = 0u;
        }

        unit.runtime_role_selector = roleSelector;
        // 4274B5 partitions contexts at the first behavior 2/3/8, not at hostile().
        enemy_context = enemy_context || unit.behavior == 2 || unit.behavior == 3 || unit.behavior == 8;
        if (bin_.at(header + 21) != 3 && (enemy_context || unit.npc_class()))
        {
            int factor = kinds_.at(kind + 20);
            int minimum = proficiency_difficulty_scale_ * int(difficulty) * factor / 10 + stat(18) * factor / 20;
            if (minimum < 0)
            {
                minimum = 0;
            }
            else if (minimum > 999)
            {
                minimum = 999;
            }
            for (const auto& action : action_records(unit))
            {
                int type = action.fields[0];
                if (type >= 2 && type <= 7)
                {
                    auto& value = unit.weapon_proficiency[size_t(type - 2)];
                    if (value < unsigned(minimum))
                    {
                        value = unsigned(minimum);
                    }
                }
                else if ((type < 1 || type > 10) && type != 11 && type != 12 && unit.special_proficiency < unsigned(minimum))
                {
                    unit.special_proficiency = unsigned(minimum);
                }
            }
        }
        if (unit.behavior == 4)
        {
            unit.status_flags |= 0x40;
        }
        if (unit.behavior == 7)
        {
            unit.status_flags &= ~0x40u;
        }
        unit.runtime_flags30 = unit.flags30();
        unit.direction = bin_.at(p + 50) & 3;
        if (s1_rules) { unit.direction = s1_to_battle_direction[unit.direction]; }
        unit.animation_action = bin_.at(p + 50) >> 2;
        unit.first_turn = int(int8_t(bin_.at(p + 51)));
        unit.last_turn = int(int8_t(bin_.at(p + 52)));
        for (size_t j = p + 2; j < p + 16 && bin_.at(j); ++j)
        {
            unit.name.push_back(bin_.at(j));
        }
        units.push_back(std::move(unit));
    }
    size_t sections = characters + bin_.at(header + 8) * 101;
    auto section_text = [&](size_t p, unsigned n)
    {
        std::vector<uint8_t> result;
        for (unsigned i = 0; i < n && bin_.at(p + i); ++i)
        {
            result.push_back(bin_.at(p + i));
        }
        return result;
    };
    stage_name = section_text(sections + 14, word(sections));
    size_t victory = sections + 14 + word(sections) + word(sections + 2);
    victory_objective = section_text(victory, word(sections + 4));
    size_t defeat = victory + word(sections + 4) + 2 * (word(sections + 8) + word(sections + 10));
    defeat_objective = section_text(defeat, word(sections + 6));
    briefing.clear();
    size_t text = sections + 14 + word(sections);
    for (size_t i = 0; i < word(sections + 2) && bin_.at(text + i); ++i)
    {
        briefing.push_back(bin_.at(text + i));
    }
    events_ = sections + 14;
    for (unsigned i : { 0, 2, 4, 6 })
    {
        events_ += word(sections + i);
    }
    for (unsigned i : { 8, 10, 12 })
    {
        events_ += 2 * word(sections + i);
    }
    if (events_ + 4 > end || events_ + 4 + event_count() * 20 > end || events_ + 4 + word(events_ + 2) > end)
    {
        fatal("Invalid original stage event table");
    }
    stage = id;
}

auto Events::try_restore_unit_resources(Unit& unit) const -> Result<bool>
{
    unit.appearance = class_for_control(unit.appearance, unit.controllable());
    auto kw = [&](size_t p)
    {
        return unsigned(kinds_.at(p)) | (unsigned(kinds_.at(p + 1)) << 8);
    };
    if (!unit.appearance || unit.appearance > kw(22))
    {
        return Result<bool>::failure(make_error("Invalid saved unit appearance"));
    }
    size_t kind = kw(18) + (size_t(kw(20)) << 16) + size_t(unit.appearance - 1) * 37;
    unit.movement_type = int(int8_t(kinds_.at(kind + 18)));
    unit.profession.clear();
    for (size_t p = kind; p < kind + 13 && kinds_.at(p); ++p)
    {
        unit.profession.push_back(kinds_.at(p));
    }
    unit.portrait = unit.id > 0 && unit.id < 200 ? unit.id : kinds_.at(kind + 13);
    const auto importedPortrait = std::find_if(imported_role_portraits_.begin(), imported_role_portraits_.end(), [&](const auto& entry)
        {
            return entry.first == unit.id;
        });
    if (importedPortrait != imported_role_portraits_.end()) { unit.portrait = importedPortrait->second; }
    return Result<bool>::success(true);
}

auto Events::restore_unit_resources(Unit& unit) const -> void
{
    auto result = try_restore_unit_resources(unit);
    if (!result)
    {
        fatal(result.error());
    }
}

auto Events::event_count() const -> size_t
{
    if (json_stage_loaded_)
    {
        return json_event_turns_.size();
    }
    return word(events_);
}

auto Events::save_event_states() const -> std::vector<uint16_t>
{
    std::vector<uint16_t> result;
    for (size_t i = 0; i < event_count(); ++i)
    {
        result.push_back(uint16_t(int16_t(int8_t(type(i)))));
    }
    return result;
}

auto Events::try_restore_event_states(std::span<const uint16_t> states) -> Result<bool>
{
    if (!json_stage_loaded_ && states.size() != event_count())
    {
        return Result<bool>::failure(make_error("Original save event count does not match stage"));
    }
    for (auto state : states)
    {
        if (uint16_t(int16_t(int8_t(state & 255))) != state)
        {
            return Result<bool>::failure(make_error("Invalid original saved event byte"));
        }
    }
    const size_t restored_count = std::min(states.size(), event_count());
    for (size_t i = 0; i < restored_count; ++i)
    {
        if (event_types_.size() < event_count()) { event_types_.resize(event_count()); }
        event_types_[i] = uint8_t(states[i]);
    }
    return Result<bool>::success(true);
}

auto Events::restore_event_states(std::span<const uint16_t> states) -> void
{
    auto result = try_restore_event_states(states);
    if (!result)
    {
        fatal(result.error());
    }
}

auto Events::try_event_word(size_t event, unsigned offset) const -> Result<int>
{
    if (offset != 1 && offset != 3 && offset != 5 && offset != 7 && offset != 9)
    {
        return Result<int>::failure(make_error("Invalid original event operand"));
    }
    if (event < json_event_operands_.size())
    {
        return Result<int>::success(json_event_operands_.at(event).at((offset - 1) / 2));
    }
    auto position = try_record(event);
    if (!position)
    {
        return Result<int>::failure(position.error());
    }
    return Result<int>::success(int(int16_t(word(position.value() + offset))));
}

auto Events::event_word(size_t event, unsigned offset) const -> int { return try_event_word(event, offset).value(); }

auto Events::clear_stage_flags() -> void
{
    // DR 612A8 只清除旗标 1～30，后续关卡仍会读取 31、32 等分支旗标。
    std::fill_n(flags.begin(), dr_rules ? 30 : 40, uint8_t(0));
}

auto Events::completion_flag(size_t event) const -> unsigned
{
    if (event < json_event_completion_flags_.size())
    {
        return json_event_completion_flags_.at(event);
    }
    return bin_.at(record(event) + 11);
}

auto Events::type(size_t event) const -> unsigned
{
    if (event < event_types_.size() && event_types_[event]) { return *event_types_[event]; }
    return event < json_event_overrides_.size() && json_event_overrides_[event].type ? *json_event_overrides_[event].type : bin_.at(record(event));
}

auto Events::turn(size_t event) const -> unsigned
{
    if (event < json_event_turns_.size())
    {
        return json_event_turns_.at(event);
    }
    return word(record(event) + 3);
}

auto Events::flag(size_t event) const -> unsigned
{
    if (event < json_event_flags_.size())
    {
        return json_event_flags_.at(event);
    }
    return event < json_event_overrides_.size() && json_event_overrides_[event].flag ? *json_event_overrides_[event].flag : word(record(event) + 3);
}

auto Events::condition(size_t event) const -> unsigned
{
    if (event < json_event_conditions_.size())
    {
        return json_event_conditions_.at(event);
    }
    return event < json_event_overrides_.size() && json_event_overrides_[event].condition ? *json_event_overrides_[event].condition : word(record(event) + 1);
}

auto Events::flag_trigger(size_t event) const -> bool
{
    unsigned f = flag(event);
    return type(event) == 5 && f >= 1 && f <= 80 && flags[f - 1] != 0;
}

auto Events::try_choose(size_t event, unsigned selected) -> Result<bool>
{
    if (event >= event_count() || !flag_trigger(event) || condition(event) != 0 || selected < 1 || selected >= line_count(event))
    {
        return Result<bool>::failure(make_error("Invalid original event choice"));
    }
    flags[flag(event) - 1] = uint8_t(selected);
    flags[11] = uint8_t(selected);
    complete(event);
    return Result<bool>::success(true);
}

auto Events::choose(size_t event, unsigned selected) -> void
{
    auto result = try_choose(event, selected);
    if (!result)
    {
        report_error(result.error());
    }
}

auto Events::branch_trigger(size_t event) const -> bool
{
    unsigned f = flag(event);
    return type(event) == 5 && condition(event) >= 1 && condition(event) <= 4 && f >= 1 && f <= 80 && flags[f - 1] == condition(event);
}

auto Events::consume_branch(size_t event) -> void { flags.at(flag(event) - 1) = 0; }

auto Events::flag_dialogue_trigger(size_t event) const -> bool
{
    unsigned f = flag(event);
    return type(event) == 9 && condition(event) == 0 && f >= 1 && f <= 80 && flags[f - 1] > 0;
}

auto Events::line_count(size_t event) const -> unsigned
{
    if (has_opening_dialogue_override(event))
    {
        return unsigned(event == 0 ? opening_dialogue_override_.size() : opening_choice_override_.size());
    }
    if (event < json_line_overrides_.size() && (json_stage_loaded_ || !json_line_overrides_[event].empty()))
    {
        return unsigned(json_line_overrides_[event].size());
    }
    return word(record(event) + 18);
}

auto Events::turn_trigger(size_t event, unsigned current_turn) const -> bool
{
    return type(event) == 1 && condition(event) == 0 && turn(event) == current_turn;
}

auto Events::set_external_dialogue(Line line) -> void
{
    json_stage_loaded_ = true;
    json_event_turns_ = { 0 };
    json_line_overrides_ = { { std::move(line) } };
}

auto Events::try_line(size_t event, size_t index) const -> Result<Line>
{
    auto invalid = []
    {
        return Result<Line>::failure(make_error("Invalid original dialogue text range"));
    };
    if (event >= event_count())
    {
        return invalid();
    }
    if (has_opening_dialogue_override(event))
    {
        const auto& lines = event == 0 ? opening_dialogue_override_ : opening_choice_override_;
        if (index >= lines.size())
        {
            return invalid();
        }
        return Result<Line>::success(lines.at(index));
    }
    if (event < json_line_overrides_.size() && !json_line_overrides_[event].empty())
    {
        if (index >= json_line_overrides_[event].size())
        {
            return invalid();
        }
        return Result<Line>::success(json_line_overrides_[event].at(index));
    }
    unsigned count = line_count(event);
    if (index >= count)
    {
        return invalid();
    }
    ResourceReader reader(bin_);
    size_t offset = reader.number(record(event) + 12, 4);
    if (offset > bin_.size() - events_)
    {
        return invalid();
    }
    size_t start = events_ + offset;
    if (!reader.extent(start, size_t(count) * 23))
    {
        return Result<Line>::failure(reader.error());
    }
    size_t p = start + index * 23;
    Line result{ int(int16_t(reader.number(p))), {}, {} };
    result.music_before = int(int16_t(reader.number(p + 2)));
    result.music_after = int(int16_t(reader.number(p + 4)));
    for (size_t i = p + 6; i < p + 19 && bin_[i]; ++i)
    {
        result.name.push_back(bin_[i]);
    }
    size_t text = start + size_t(count) * 23 + reader.number(p + 19), length = reader.number(p + 21);
    size_t end = events_ + 4 + word(events_ + 2);
    if (!length || text > end || length > end - text || !reader.extent(text, length))
    {
        return invalid();
    }
    if (bin_[text + length - 1] != 0)
    {
        return invalid();
    }
    result.text.assign(bin_.begin() + text, bin_.begin() + text + length - 1);
    return Result<Line>::success(std::move(result));
}

auto Events::try_import_items(const std::filesystem::path& path) -> Result<bool>
{
    std::ifstream input(path, std::ios::binary);
    if (!input) { return Result<bool>::failure(make_error("Cannot open imported items: " + path_utf8(path))); }
    auto json = nlohmann::json::parse(input, nullptr, false);
    ResourceReader original(items_);
    const unsigned count = original.number(0);
    if (!original || !json.is_object() || !json.contains("base_item_count") || !json.at("base_item_count").is_number_unsigned()
        || json.at("base_item_count").get<uint64_t>() != count || !json.contains("records") || !json.at("records").is_array()
        || json.at("records").empty() || json.at("records").size() > 65535 - count || !original.extent(2, size_t(count) * 38))
    {
        return Result<bool>::failure(make_error("Imported items do not extend the current item table: " + path_utf8(path)));
    }
    std::vector<uint8_t> combined(items_.begin(), items_.begin() + 2 + size_t(count) * 38);
    size_t index = count;
    for (const auto& entry : json.at("records"))
    {
        ++index;
        if (!entry.is_object() || !entry.contains("id") || !entry.at("id").is_number_unsigned() || entry.at("id").get<uint64_t>() != index
            || !entry.contains("ne_record") || !entry.at("ne_record").is_array() || entry.at("ne_record").size() != 38)
        {
            return Result<bool>::failure(make_error("Invalid imported item index=" + std::to_string(index)));
        }
        for (const auto& byte : entry.at("ne_record"))
        {
            if (!byte.is_number_unsigned() || byte.get<uint64_t>() > 255) { return Result<bool>::failure(make_error("Invalid imported item byte index=" + std::to_string(index))); }
            combined.push_back(uint8_t(byte.get<unsigned>()));
        }
    }
    combined[0] = uint8_t(index);
    combined[1] = uint8_t(index >> 8);
    items_ = SharedBytes(std::move(combined));
    return Result<bool>::success(true);
}

auto Events::try_import_classes(const std::filesystem::path& directory) -> Result<bool>
{
    const auto read = [&](const char* name) -> Result<nlohmann::json>
    {
        const auto path = directory / name;
        std::ifstream input(path, std::ios::binary);
        if (!input) { return Result<nlohmann::json>::failure(make_error("Cannot open imported class data: " + path_utf8(path))); }
        auto json = nlohmann::json::parse(input, nullptr, false);
        if (json.is_discarded() || !json.is_object() || !json.contains("records") || !json.at("records").is_array())
        {
            return Result<nlohmann::json>::failure(make_error("Invalid imported class data: " + path_utf8(path)));
        }
        return Result<nlohmann::json>::success(std::move(json));
    };
    auto classes = read("classes.json"), actions = read("actions.json");
    if (!classes) { return Result<bool>::failure(classes.error()); }
    if (!actions) { return Result<bool>::failure(actions.error()); }
    ResourceReader original(kinds_);
    const unsigned count = original.number(22);
    const size_t records = original.number(18, 4), actionDirectory = original.number(30, 4);
    const auto& imported = classes.value();
    const auto& importedActions = actions.value().at("records");
    const size_t added = imported.at("records").size();
    if (imported_class_base_ || !imported.contains("matchup") || !imported.at("matchup").is_object())
    {
        return Result<bool>::failure(make_error("Missing or already registered imported class matchup table"));
    }
    const auto& matchup = imported.at("matchup");
    if (!matchup.contains("category_count") || !matchup.at("category_count").is_number_unsigned()
        || matchup.at("category_count").get<uint64_t>() < 1 || matchup.at("category_count").get<uint64_t>() > 127
        || !matchup.contains("ne_record") || !matchup.at("ne_record").is_array())
    {
        return Result<bool>::failure(make_error("Invalid imported class matchup directory"));
    }
    const unsigned categories = matchup.at("category_count").get<unsigned>();
    if (matchup.at("ne_record").size() != size_t(categories) * categories)
    {
        return Result<bool>::failure(make_error("Invalid imported class matchup extent"));
    }
    std::vector<uint8_t> matchupData;
    for (const auto& byte : matchup.at("ne_record"))
    {
        if (!byte.is_number_unsigned() || byte.get<uint64_t>() > 255) { return Result<bool>::failure(make_error("Invalid imported class matchup byte")); }
        matchupData.push_back(uint8_t(byte.get<unsigned>()));
    }
    if (!original || !count || !imported.contains("base_class_count") || !imported.at("base_class_count").is_number_unsigned()
        || imported.at("base_class_count").get<uint64_t>() != count || !added || added > 65535 - count
        || !original.extent(records, size_t(count) * 37) || !original.extent(actionDirectory, size_t(count) * 4))
    {
        return Result<bool>::failure(make_error("Imported classes do not extend the current class table"));
    }
    std::vector<uint8_t> classRecords(kinds_.begin() + records, kinds_.begin() + records + size_t(count) * 37);
    std::vector<std::array<unsigned, 2>> ranges;
    size_t originalActionCount = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        const unsigned first = original.number(actionDirectory + size_t(i) * 4), length = original.number(actionDirectory + size_t(i) * 4 + 2);
        ranges.push_back({ first, length });
        originalActionCount = std::max(originalActionCount, size_t(first) + length);
    }
    const size_t actionRecords = actionDirectory + size_t(count) * 4;
    if (!original.extent(actionRecords, originalActionCount * 23) || originalActionCount + importedActions.size() > 32767)
    {
        return Result<bool>::failure(make_error("Imported action table exceeds the supported range"));
    }
    const auto appendRecord = [](const nlohmann::json& entry, size_t length, std::vector<uint8_t>& output) -> bool
    {
        if (!entry.is_object() || !entry.contains("ne_record") || !entry.at("ne_record").is_array() || entry.at("ne_record").size() != length) { return false; }
        for (const auto& byte : entry.at("ne_record"))
        {
            if (!byte.is_number_unsigned() || byte.get<uint64_t>() > 255) { return false; }
            output.push_back(uint8_t(byte.get<unsigned>()));
        }
        return true;
    };
    for (size_t i = 0; i < added; ++i)
    {
        const auto& entry = imported.at("records").at(i);
        if (!entry.is_object() || !entry.contains("id") || !entry.at("id").is_number_unsigned()
            || entry.at("id").get<uint64_t>() != count + i + 1 || !entry.contains("action_start") || !entry.at("action_start").is_number_unsigned()
            || !entry.contains("action_count") || !entry.at("action_count").is_number_unsigned()
            || !appendRecord(entry, 37, classRecords))
        {
            return Result<bool>::failure(make_error("Invalid imported class record index=" + std::to_string(i)));
        }
        const auto first = entry.at("action_start").get<uint64_t>(), length = entry.at("action_count").get<uint64_t>();
        const unsigned category = classRecords.at((size_t(count) + i) * 37 + 17);
        if (!category || category > categories) { return Result<bool>::failure(make_error("Invalid imported class category")); }
        if (first > importedActions.size() || length > importedActions.size() - first)
        {
            return Result<bool>::failure(make_error("Invalid imported class action range index=" + std::to_string(i)));
        }
        ranges.push_back({ unsigned(originalActionCount + first), unsigned(length) });
    }
    std::vector<uint8_t> actionData(kinds_.begin() + actionRecords, kinds_.begin() + actionRecords + originalActionCount * 23);
    for (const auto& action : importedActions)
    {
        if (!appendRecord(action, 23, actionData)) { return Result<bool>::failure(make_error("Invalid imported action record")); }
    }
    std::vector<uint8_t> combined(kinds_.begin(), kinds_.end());
    const auto put = [&](size_t offset, uint32_t value, unsigned length)
    {
        for (unsigned i = 0; i < length; ++i) { combined.at(offset + i) = uint8_t(value >> (i * 8)); }
    };
    put(18, uint32_t(combined.size()), 4);
    combined.insert(combined.end(), classRecords.begin(), classRecords.end());
    put(22, unsigned(count + added), 2);
    put(30, uint32_t(combined.size()), 4);
    for (const auto& range : ranges)
    {
        const size_t offset = combined.size();
        combined.resize(offset + 4);
        put(offset, range[0], 2);
        put(offset + 2, range[1], 2);
    }
    combined.insert(combined.end(), actionData.begin(), actionData.end());
    kinds_ = SharedBytes(std::move(combined));
    imported_class_matchup_ = std::move(matchupData);
    imported_class_base_ = count;
    imported_category_count_ = categories;
    return Result<bool>::success(true);
}

auto Events::try_import_stage(const std::filesystem::path& directory, unsigned id) -> Result<bool>
{
    if (!is_fourth_stage(id)) { return Result<bool>::failure(make_error("Invalid imported stage ID")); }
    auto created = create(root_, difficulty);
    if (!created) { return Result<bool>::failure(created.error()); }
    auto candidate = std::move(created).value();
    auto classes = candidate.try_import_classes(directory);
    if (!classes) { return classes; }
    auto items = candidate.try_import_items(directory / "items.json");
    if (!items) { return items; }
    const auto path = directory / ("stage-" + std::to_string(id - 400) + ".json");
    auto roster = candidate.try_import_roster(path, true);
    if (!roster) { return roster; }
    auto script = candidate.try_load_imported_script(path, id, true);
    if (!script) { return script; }
    using std::swap;
    swap(*this, candidate);
    return Result<bool>::success(true);
}

auto Events::try_import_roster(const std::filesystem::path& path, bool runtime_identities) -> Result<bool>
{
    std::ifstream input(path, std::ios::binary);
    if (!input) { return Result<bool>::failure(make_error("Cannot open imported roster: " + path_utf8(path))); }
    const auto json = nlohmann::json::parse(input, nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("units") || !json.at("units").is_array() || !imported_class_base_)
    {
        return Result<bool>::failure(make_error("Imported roster requires registered classes and a unit array"));
    }
    ResourceReader classes(kinds_), items(items_);
    const size_t records = classes.number(18, 4);
    const unsigned classCount = classes.number(22), itemCount = items.number(0);
    if (!classes.extent(records, size_t(classCount) * 37) || !items.extent(2, size_t(itemCount) * 38))
    {
        return Result<bool>::failure(make_error("Invalid imported roster resource tables"));
    }
    std::vector<Unit> roster;
    std::unordered_map<unsigned, unsigned> rolePortraits;
    std::unordered_map<unsigned, std::string> runtimeRoles;
    std::unordered_map<std::string, unsigned> runtimeKeys;
    const auto number = [](const nlohmann::json& entry, const char* key, int minimum, int maximum, int& value) -> bool
    {
        if (!entry.contains(key) || !entry.at(key).is_number_integer()) { return false; }
        const auto& field = entry.at(key);
        if (field.is_number_unsigned() && field.get<uint64_t>() > uint64_t(maximum)) { return false; }
        const int64_t n = field.get<int64_t>();
        if (n < minimum || n > maximum) { return false; }
        value = int(n);
        return true;
    };
    for (const auto& source : json.at("units"))
    {
        Unit unit{};
        int id = 0, appearance = 0, direction = 0, action = 0;
        if (!source.is_object() || !number(source, "id", 0, 65535, id)
            || !number(source, "appearance", int(imported_class_base_ + 1), int(classCount), appearance)
            || !number(source, "level", 1, 32767, unit.level) || !number(source, "x", -32768, 32767, unit.x)
            || !number(source, "y", -32768, 32767, unit.y) || !number(source, "direction", 0, 3, direction)
            || !number(source, "animation_action", 0, 63, action) || !number(source, "behavior", -128, 127, unit.behavior)
            || !number(source, "first_turn", -128, 127, unit.first_turn) || !number(source, "last_turn", -128, 127, unit.last_turn)
            || !source.contains("name") || !read_json_text(source.at("name"), unit.name))
        {
            return Result<bool>::failure(make_error("Invalid imported roster identity or deployment index=" + std::to_string(roster.size())));
        }
        if (runtime_identities)
        {
            int sourceId = 0, runtimeId = 0;
            if (!number(source, "source_id", 0, 65535, sourceId) || sourceId != id
                || !number(source, "runtime_id", 16384, 32767, runtimeId)
                || !source.contains("role_key") || !source.at("role_key").is_string() || source.at("role_key").get<std::string>().empty())
            {
                return Result<bool>::failure(make_error("Invalid imported runtime role identity index=" + std::to_string(roster.size())));
            }
            const auto roleKey = source.at("role_key").get<std::string>();
            const auto [byId, newId] = runtimeRoles.emplace(unsigned(runtimeId), roleKey);
            const auto [byKey, newKey] = runtimeKeys.emplace(roleKey, unsigned(runtimeId));
            if ((!newId && byId->second != roleKey) || (!newKey && byKey->second != unsigned(runtimeId)))
            {
                return Result<bool>::failure(make_error("Conflicting imported runtime role identity index=" + std::to_string(roster.size())));
            }
            id = runtimeId;
        }
        unit.id = unsigned(id);
        unit.appearance = unsigned(appearance);
        unit.direction = unsigned(direction);
        unit.animation_action = unsigned(action);
        int allegiance = 0, physicalXp = 0;
        if (!number(source, "allegiance_tag", 0, 15, allegiance) || !number(source, "ai_role10", -128, 127, unit.ai_role10)
            || !number(source, "persistent_role6", -128, 127, unit.persistent_role6) || !number(source, "retreat_role14", -128, 127, unit.retreat_role14)
            || !number(source, "physical_kill_xp", 0, 65535, physicalXp) || !source.contains("learned")
            || !source.at("learned").is_array() || source.at("learned").size() != unit.learned.size())
        {
            return Result<bool>::failure(make_error("Invalid imported roster role metadata"));
        }
        unit.allegiance_tag = unsigned(allegiance);
        unit.physical_kill_xp = unsigned(physicalXp);
        for (size_t i = 0; i < unit.learned.size(); ++i)
        {
            const auto& learned = source.at("learned").at(i);
            if (!learned.is_number_unsigned() || learned.get<uint64_t>() > 65535) { return Result<bool>::failure(make_error("Invalid imported roster proficiency")); }
            unit.learned[i] = learned.get<unsigned>();
        }
        unit.runtime_role_selector = unit.behavior == 3 ? 1 : 0;
        if (unit.behavior == 4) { unit.status_flags |= 0x40; }
        for (auto [key, target] : { std::pair{ "hp", &unit.hp }, { "mp", &unit.mp }, { "st", &unit.st }, { "sp", &unit.sp },
                 { "strikeback", &unit.strikeback }, { "attack", &unit.attack }, { "defense", &unit.defense }, { "fencing", &unit.fencing }, { "tactics", &unit.tactics } })
        {
            if (!number(source, key, -32768, 32767, *target)) { return Result<bool>::failure(make_error("Invalid imported roster stat: " + std::string(key))); }
        }
        const size_t kind = records + size_t(unit.appearance - 1) * 37;
        unit.max_hp = unit.hp;
        unit.max_mp = unit.mp;
        unit.max_st = unit.st;
        unit.max_sp = unit.sp;
        unit.attack_limit = unit.attack;
        unit.defense_limit = unit.defense;
        unit.base_tactics = unit.tactics;
        unit.experience_threshold = classes.number(kind + 14);
        unit.kind_attribute = kinds_.at(kind + 26);
        unit.base_action_points = int(int8_t(kinds_.at(kind + 21)));
        if (!try_restore_unit_resources(unit)) { return Result<bool>::failure(make_error("Invalid imported roster profession")); }
        const unsigned sourceId = source.at("id").get<unsigned>();
        unit.portrait = sourceId > 0 && sourceId < 200 ? sourceId : kinds_.at(kind + 13);
        rolePortraits[unit.id] = unit.portrait;
        const unsigned ability = kinds_.at(kind + 19);
        if (ability) { unit.abilities = uint32_t(1) << ((ability - 1) & 31); }
        if (!source.contains("runtime_equipment") || !source.at("runtime_equipment").is_array() || source.at("runtime_equipment").size() != 6
            || !source.contains("runtime_inventory") || !source.at("runtime_inventory").is_array() || source.at("runtime_inventory").size() != 4)
        {
            return Result<bool>::failure(make_error("Invalid imported roster inventory framing"));
        }
        unit.carried_items.emplace();
        for (size_t i = 0; i < 4; ++i)
        {
            const auto& item = source.at("runtime_inventory").at(i);
            if (!item.is_number_unsigned() || item.get<uint64_t>() > itemCount) { return Result<bool>::failure(make_error("Invalid imported carried item")); }
            unit.carried_items->at(i) = uint16_t(item.get<unsigned>());
        }
        for (const auto& item : source.at("runtime_equipment"))
        {
            if (!item.is_number_unsigned() || item.get<uint64_t>() > itemCount) { return Result<bool>::failure(make_error("Invalid imported equipment item")); }
            const unsigned id = item.get<unsigned>();
            if (!id) { continue; }
            const unsigned type = items_.at(2 + size_t(id - 1) * 38 + 14);
            if (type >= 1 && type <= 6) { unit.equipment[0] = id; }
            else if (type >= 7 && type <= 11) { unit.equipment[type - 6] = id; }
            else if (type != 12) { return Result<bool>::failure(make_error("Unsupported imported equipment type")); }
        }
        for (unsigned id : unit.equipment)
        {
            if (!id) { continue; }
            const size_t p = 2 + size_t(id - 1) * 38;
            const int attack = int(int16_t(items.number(p + 17))), defense = int(int8_t(items_.at(p + 21))), ap = int(int8_t(items_.at(p + 24)));
            unit.attack += attack;
            unit.attack_limit += attack;
            unit.defense += defense;
            unit.defense_limit += defense;
            unit.base_action_points += ap;
            unit.equipment_stat_deltas[0] += attack;
            unit.equipment_stat_deltas[1] += defense;
            unit.equipment_stat_deltas[3] += ap;
        }
        unit.action_points = unit.max_action_points = unit.base_action_points;
        roster.push_back(std::move(unit));
    }
    units = std::move(roster);
    imported_role_portraits_.assign(rolePortraits.begin(), rolePortraits.end());
    return Result<bool>::success(true);
}

auto Events::try_load_stage_json(unsigned id) -> Result<bool>
{
    const bool imported = is_fourth_stage(id);
    if (!imported && std::filesystem::is_regular_file(root_ / "content.json")) { return Result<bool>::success(false); }
    auto path = stage_content_file(root_, "stage-" + std::to_string(id) + ".json");
    if (imported) { path = legacy_dr_preview_root(root_) / ("stage-" + std::to_string(id - 400) + ".json"); }
    return try_load_imported_script(path, id);
}

auto Events::try_load_imported_script(const std::filesystem::path& path, unsigned id, bool runtime_identities) -> Result<bool>
{
    if (id == 0 || id > 502) { return Result<bool>::failure(make_error("Invalid stage script ID")); }
    auto candidate = *this;
    auto loaded = candidate.try_load_script_json(path, id, runtime_identities);
    if (!loaded || !loaded.value()) { return loaded; }
    if (is_fourth_stage(id))
    {
        candidate.stage = id;
        candidate.opening_dialogue_override_.clear();
        candidate.opening_choice_override_.clear();
    }
    using std::swap;
    swap(*this, candidate);
    return loaded;
}

auto Events::try_load_script_json(const std::filesystem::path& path, unsigned id, bool runtime_identities) -> Result<bool>
{
    const bool imported = is_fourth_stage(id);
    if (id != 140 && id < 201)
    {
        return Result<bool>::success(false);
    }
    if (!std::filesystem::exists(path))
    {
        if (imported) { return Result<bool>::failure(make_error("Missing imported stage script: " + path_utf8(path))); }
        return Result<bool>::success(false);
    }
    static std::mutex parsed_stage_json_mutex;
    static std::unordered_map<std::string, nlohmann::json> parsed_stage_json;
    const auto key = path_utf8(std::filesystem::weakly_canonical(path));
    std::lock_guard lock(parsed_stage_json_mutex);
    auto found = parsed_stage_json.find(key);
    if (found == parsed_stage_json.end())
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            return Result<bool>::failure(make_error("Cannot open stage JSON: " + path_utf8(path)));
        }
        std::string text(std::istreambuf_iterator<char>(input), {});
        auto parsed = nlohmann::json::parse(text, nullptr, false);
        found = parsed_stage_json.emplace(key, std::move(parsed)).first;
        std::println(stderr, "JSON stage parsed: stage={} path={}", id, path_utf8(path));
    }
    const auto& json = found->second;
    if (json.is_discarded() || !json.is_object())
    {
        return Result<bool>::failure(make_error("Invalid stage JSON format: " + path_utf8(path)));
    }
    std::unordered_map<int, int> runtimeRoles;
    std::unordered_map<int, int> runtimeSources;
    if (runtime_identities)
    {
        if (!imported || !json.contains("role_references") || !json.at("role_references").is_array())
        {
            return Result<bool>::failure(make_error("Missing imported script role references: " + path_utf8(path)));
        }
        for (const auto& reference : json.at("role_references"))
        {
            if (!reference.is_object() || !reference.contains("source_id") || !reference.at("source_id").is_number_integer()
                || !reference.contains("runtime_id") || !reference.at("runtime_id").is_number_integer())
            {
                return Result<bool>::failure(make_error("Invalid imported script role reference: " + path_utf8(path)));
            }
            const auto& sourceField = reference.at("source_id");
            const auto& targetField = reference.at("runtime_id");
            if ((sourceField.is_number_unsigned() && sourceField.get<uint64_t>() > 65535)
                || (targetField.is_number_unsigned() && targetField.get<uint64_t>() > 32767))
            {
                return Result<bool>::failure(make_error("Invalid imported script role range: " + path_utf8(path)));
            }
            const auto source = sourceField.get<int64_t>(), target = targetField.get<int64_t>();
            if (source < 1 || source > 65535 || target < 16384 || target > 32767 || !runtimeRoles.emplace(int(source), int(target)).second
                || !runtimeSources.emplace(int(target), int(source)).second)
            {
                return Result<bool>::failure(make_error("Conflicting imported script role reference: " + path_utf8(path)));
            }
        }
    }
    if (id == 140)
    {
        if (!json.contains("route") || !json.at("route").is_object() || !json.at("route").contains("fantasy_stage")
            || !json.at("route").at("fantasy_stage").is_number_unsigned())
        {
            return Result<bool>::failure(make_error("Invalid fantasy stage route: " + path_utf8(path)));
        }
    }
    if (id >= 201 && !imported && json.contains("player_party") && json.at("player_party").is_array())
    {
        if (json.contains("route") && json.at("route").is_object() && json.at("route").contains("interbattle_town_id")
            && json.at("route").at("interbattle_town_id").is_number_unsigned())
        {
            interbattle_town_id = json.at("route").at("interbattle_town_id").get<unsigned>();
        }
        for (const auto& entry : json.at("player_party"))
        {
            if (!entry.is_object() || !entry.contains("role_id") || !entry.at("role_id").is_number()
                || !entry.contains("deployment") || !entry.at("deployment").is_object())
            {
                return Result<bool>::failure(make_error("Invalid third-route player party: " + path_utf8(path)));
            }
            const auto& deployment = entry.at("deployment");
            if (!deployment.contains("x") || !deployment.contains("y") || !deployment.contains("direction")
                || !deployment.at("x").is_number() || !deployment.at("y").is_number()
                || !deployment.at("direction").is_number() || deployment.at("direction").get<int>() < 0)
            {
                return Result<bool>::failure(make_error("Invalid third-route deployment: " + path_utf8(path)));
            }
            json_deployment_slots_.push_back({ deployment.at("x").get<int>(), deployment.at("y").get<int>(), deployment.at("direction").get<unsigned>(), entry.at("role_id").get<int>(), false });
        }
        if (!json.contains("deployment") || !json.at("deployment").is_array())
        {
            return Result<bool>::failure(make_error("Third-route stage requires an original deployment field: " + path_utf8(path)));
        }
        json_deployment_slots_.clear();
        json_deployment_loaded_ = true;
        for (const auto& slot : json.at("deployment"))
        {
            if (!slot.is_object() || !slot.contains("x") || !slot.contains("y") || !slot.contains("direction")
                || !slot.at("x").is_number() || !slot.at("y").is_number()
                || !slot.at("direction").is_number()
                || slot.at("direction").get<int>() < 0)
            {
                return Result<bool>::failure(make_error("Invalid third-route deployment slot: " + path_utf8(path)));
            }
            json_deployment_slots_.push_back({ slot.at("x").get<int>(), slot.at("y").get<int>(), slot.at("direction").get<unsigned>(), slot.value("role_id", 0), slot.value("fixed", false) });
        }
    }
    for (const char* key : { "map_id", "music", "name", "briefing", "objectives", "events" })
    {
        if (!json.contains(key)) { return Result<bool>::failure(make_error("Missing stage JSON field '" + std::string(key) + "': " + path_utf8(path))); }
    }
    if (!json.at("events").is_array())
    {
        return Result<bool>::failure(make_error("Invalid stage JSON events: " + path_utf8(path)));
    }
    if (imported)
    {
        if (json.contains("initial_flags"))
        {
            if (!json.at("initial_flags").is_array()) { return Result<bool>::failure(make_error("Invalid imported initial flags: " + path_utf8(path))); }
            for (const auto& flag : json.at("initial_flags"))
            {
                if (!flag.is_number_unsigned() || flag.get<uint64_t>() < 1 || flag.get<uint64_t>() > flags.size())
                {
                    return Result<bool>::failure(make_error("Invalid imported initial flag: " + path_utf8(path)));
                }
                flags[size_t(flag.get<unsigned>() - 1)] = 1;
            }
        }
        for (size_t i = 0; i < json.at("events").size(); ++i)
        {
            const auto& event = json.at("events")[i];
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_number_unsigned()
                || event.at("type").get<uint64_t>() > 255 || !event.contains("completion_flag")
                || !event.at("completion_flag").is_number_unsigned() || event.at("completion_flag").get<uint64_t>() > 80)
            {
                return Result<bool>::failure(make_error("Unmapped or invalid imported event stage=" + std::to_string(id) + " event=" + std::to_string(i)));
            }
        }
        if (imported && (!json.at("map_id").is_number_unsigned() || !json.at("music").is_number_unsigned()))
        {
            return Result<bool>::failure(make_error("Invalid imported script header: " + path_utf8(path)));
        }
    }
    if (id == 140 || id >= 201)
    {
        const auto& events = json.at("events");
        json_event_turns_.assign(events.size(), 0);
        json_event_flags_.assign(events.size(), 0);
        json_event_conditions_.assign(events.size(), 0);
        json_event_completion_flags_.assign(events.size(), 0);
        json_event_operands_.assign(events.size(), {});
        event_types_.assign(events.size(), std::nullopt);
        json_stage_loaded_ = true;
    }
    if (id >= 201 && !imported)
    {
        if (!json.contains("units") || !json.at("units").is_array())
        {
            return Result<bool>::failure(make_error("Invalid third-route JSON units: " + path_utf8(path)));
        }
        // JSON可删去原固定角色；其余模板按身份顺序匹配，不能把后一个角色套到被删角色的属性上。
        std::vector<Unit> retained_units;
        size_t source_index = 0;
        for (const auto& unit : units)
        {
            if (unit.behavior == 0)
            {
                if (unit.id != 12) { retained_units.push_back(unit); }
                continue;
            }
            if (source_index < json.at("units").size())
            {
                const auto& source = json.at("units").at(source_index);
                if (!source.is_object() || !source.contains("id") || !source.at("id").is_number_unsigned()
                    || !source.contains("appearance") || !source.at("appearance").is_number_unsigned())
                {
                    return Result<bool>::failure(make_error("Invalid third-route unit identity: " + path_utf8(path)));
                }
                if (source.at("id").get<unsigned>() == unit.id && source.at("appearance").get<unsigned>() == unit.appearance)
                {
                    retained_units.push_back(unit);
                    ++source_index;
                }
            }
        }
        if (source_index != json.at("units").size())
        {
            return Result<bool>::failure(make_error("Third-route JSON unit identity does not match stage data: " + path_utf8(path)));
        }
        units = std::move(retained_units);
        std::vector<size_t> json_unit_targets;
        for (size_t i = 0; i < units.size(); ++i)
        {
            if (units[i].behavior != 0) { json_unit_targets.push_back(i); }
        }
        if (!json.contains("units") || !json.at("units").is_array() || json.at("units").size() != json_unit_targets.size())
        {
            return Result<bool>::failure(make_error("Third-route JSON non-player unit count does not match stage data: " + path_utf8(path)));
        }
        const auto read_unit_number = [&](const nlohmann::json& item, const char* key, int& value) -> bool
        {
            if (!item.contains(key) || !item.at(key).is_number_integer()) { return false; }
            value = item.at(key).get<int>();
            return true;
        };
        for (size_t i = 0; i < json_unit_targets.size(); ++i)
        {
            const auto& source = json.at("units").at(i);
            auto& target = units.at(json_unit_targets.at(i));
            if (!source.is_object()) { return Result<bool>::failure(make_error("Invalid third-route JSON unit: " + path_utf8(path))); }
            int value = 0;
            if (!read_unit_number(source, "id", value)) { return Result<bool>::failure(make_error("Missing third-route unit id: " + path_utf8(path))); }
            target.id = unsigned(value);
            if (!read_unit_number(source, "appearance", value)) { return Result<bool>::failure(make_error("Missing third-route unit appearance: " + path_utf8(path))); }
            target.appearance = unsigned(value);
            for (const char* key : { "x", "y", "first_turn", "last_turn", "behavior", "hp" })
            {
                if (!read_unit_number(source, key, value)) { return Result<bool>::failure(make_error("Missing third-route unit field: " + std::string(key))); }
            }
            target.x = source.at("x").get<int>();
            target.y = source.at("y").get<int>();
            target.first_turn = source.at("first_turn").get<int>();
            target.last_turn = source.at("last_turn").get<int>();
            target.behavior = source.at("behavior").get<int>();
            target.hp = source.at("hp").get<int>();
            target.max_hp = source.value("max_hp", target.hp);
            if (target.max_hp <= 0) { target.max_hp = target.hp; }
            if (!source.contains("direction") || !source.at("direction").is_number_integer() || source.at("direction").get<int>() < 0
                || !source.contains("animation_action") || !source.at("animation_action").is_number_integer() || source.at("animation_action").get<int>() < 0)
            {
                return Result<bool>::failure(make_error("Missing third-route unit facing: " + path_utf8(path)));
            }
            target.direction = unsigned(source.at("direction").get<int>());
            target.animation_action = unsigned(source.at("animation_action").get<int>());
            if (!source.contains("equipment") || !source.at("equipment").is_array() || source.at("equipment").size() != target.equipment.size())
            {
                return Result<bool>::failure(make_error("Missing third-route unit equipment: " + path_utf8(path)));
            }
            for (size_t slot = 0; slot < units[i].equipment.size(); ++slot)
            {
                if (!source.at("equipment").at(slot).is_number_unsigned())
                {
                    return Result<bool>::failure(make_error("Invalid third-route unit equipment: " + path_utf8(path)));
                }
                target.equipment[slot] = source.at("equipment").at(slot).get<unsigned>();
            }
        }
    }
    if (json.at("events").size() != event_count())
    {
        return Result<bool>::failure(make_error("Stage JSON event count mismatch: " + path_utf8(path)));
    }
    auto read_text = [&](const nlohmann::json& item, const char* key, std::vector<uint8_t>& output) -> bool
    {
        if (!item.contains(key))
        {
            return false;
        }
        return read_json_text(item.at(key), output);
    };
    auto read_optional_text = [&](const nlohmann::json& item, const char* key, std::vector<uint8_t>& output) -> bool
    {
        if (!item.contains(key))
        {
            return true;
        }
        return read_text(item, key, output);
    };
    std::vector<std::vector<Line>> loaded(event_count());
    std::vector<JsonEventOverride> event_overrides(event_count());
    for (size_t event = 0; event < event_count(); ++event)
    {
        const auto& source = json.at("events").at(event);
        if (!source.is_object() || !source.contains("type") || !source.at("type").is_number_unsigned()
            || !source.contains("completion_flag") || !source.at("completion_flag").is_number_unsigned())
        {
            return Result<bool>::failure(make_error("Incomplete third-route JSON event: " + path_utf8(path)));
        }
        event_types_[event] = source.at("type").get<uint8_t>();
        json_event_completion_flags_[event] = source.at("completion_flag").get<unsigned>();
        auto& operands = json_event_operands_.at(event);
        if (source.contains("condition") && source.at("condition").is_number_integer())
        {
            operands[0] = source.at("condition").get<int>();
        }
        if (source.contains("trigger") && source.at("trigger").is_object() && source.at("trigger").contains("turn")
            && source.at("trigger").at("turn").is_number_integer())
        {
            operands[1] = source.at("trigger").at("turn").get<int>();
        }
        if (source.contains("branch_flag") && source.at("branch_flag").is_number_integer())
        {
            operands[1] = source.at("branch_flag").get<int>();
        }
        const auto read_operand = [&](const char* key, size_t index) -> bool
        {
            if (!source.contains(key))
            {
                return true;
            }
            if (!source.at(key).is_number_integer())
            {
                return false;
            }
            operands.at(index) = source.at(key).get<int>();
            return true;
        };
        if (!read_operand("role_id", 1) || !read_operand("victim_role_id", 1) || !read_operand("killer_role_id", 2)
            || !read_operand("route_stage", 1))
        {
            return Result<bool>::failure(make_error("Invalid third-route event operand: " + path_utf8(path)));
        }
        if (source.contains("raw_operands") && source.at("raw_operands").is_object())
        {
            const auto& raw = source.at("raw_operands");
            for (size_t operand = 0; operand < operands.size(); ++operand)
            {
                const auto key = "offset_" + std::to_string(operand == 0 ? 1 : operand * 2 + 1);
                if (raw.contains(key) && raw.at(key).is_number_integer())
                {
                    operands.at(operand) = raw.at(key).get<int>();
                }
            }
        }
        if (runtime_identities)
        {
            std::vector<size_t> actors;
            switch (event_types_[event].value_or(0))
            {
            case 1:
            case 9:
                if (operands[0] != 0) { return Result<bool>::failure(make_error("Unmapped imported dialogue role operands")); }
                break;
            case 2:
                if (operands[0] < 0 || operands[0] > 2) { return Result<bool>::failure(make_error("Unmapped imported victory role operands")); }
                break;
            case 3:
                if (operands[0] != 2) { return Result<bool>::failure(make_error("Unmapped imported death role operands")); }
                actors = { 1 };
                break;
            case 7:
                if (operands[0] != 0) { return Result<bool>::failure(make_error("Unmapped imported movement role operands")); }
                actors = { 2 };
                break;
            case 12:
                if (operands[0] != 10 && operands[0] != 16) { return Result<bool>::failure(make_error("Unmapped imported action role operands")); }
                actors = { 2 };
                break;
            case 17:
                if (operands[0] != 0) { return Result<bool>::failure(make_error("Unmapped imported contact role operands")); }
                actors = { 2, 3 };
                break;
            case 18:
                if (operands[0] != 0) { return Result<bool>::failure(make_error("Unmapped imported transfer role operands")); }
                actors = { 3, 4 };
                break;
            default: return Result<bool>::failure(make_error("Unmapped imported script role operands"));
            }
            for (const auto index : actors)
            {
                const auto role = runtimeRoles.find(operands[index]);
                if (role == runtimeRoles.end()) { return Result<bool>::failure(make_error("Unresolved imported script actor=" + std::to_string(operands[index]))); }
                operands[index] = role->second;
            }
        }
        if (source.contains("trigger") && source.at("trigger").is_object())
        {
            const auto& trigger = source.at("trigger");
            if (trigger.contains("turn") && trigger.at("turn").is_number_unsigned())
            {
                json_event_turns_[event] = trigger.at("turn").get<unsigned>();
            }
            if (trigger.contains("flag") && trigger.at("flag").is_number_unsigned())
            {
                json_event_flags_[event] = trigger.at("flag").get<unsigned>();
            }
            if (trigger.contains("condition") && trigger.at("condition").is_number_unsigned())
            {
                json_event_conditions_[event] = trigger.at("condition").get<unsigned>();
            }
        }
        if (source.contains("any_flags") && source.at("any_flags").is_array() && !source.at("any_flags").empty()
            && source.at("any_flags").at(0).is_number_unsigned())
        {
            json_event_flags_[event] = source.at("any_flags").at(0).get<unsigned>();
        }
        if (source.contains("condition") && source.at("condition").is_number_unsigned())
        {
            json_event_conditions_[event] = source.at("condition").get<unsigned>();
        }
        if (source.contains("branch_flag") && source.at("branch_flag").is_number_unsigned())
        {
            json_event_flags_[event] = source.at("branch_flag").get<unsigned>();
        }
        if (source.contains("lines") && !source.at("lines").is_array())
        {
            return Result<bool>::failure(make_error("Invalid stage JSON event lines: " + path_utf8(path)));
        }
        if (source.contains("type"))
        {
            if (!source.at("type").is_number_unsigned()) { return Result<bool>::failure(make_error("Invalid stage JSON event type: " + path_utf8(path))); }
            event_overrides[event].type = source.at("type").get<unsigned>();
        }
        if (source.contains("condition"))
        {
            if (!source.at("condition").is_number_integer()) { return Result<bool>::failure(make_error("Invalid stage JSON event condition: " + path_utf8(path))); }
            event_overrides[event].condition = source.at("condition").get<unsigned>();
        }
        if (source.contains("branch_flag"))
        {
            if (!source.at("branch_flag").is_number_unsigned()) { return Result<bool>::failure(make_error("Invalid stage JSON branch flag: " + path_utf8(path))); }
            event_overrides[event].flag = source.at("branch_flag").get<unsigned>();
        }
        if (!source.contains("lines"))
        {
            continue;
        }
        if (source.at("lines").size() > 64)
        {
            return Result<bool>::failure(make_error("Invalid stage JSON event lines: " + path_utf8(path)));
        }
        for (const auto& item : source.at("lines"))
        {
            if (!item.is_object() || !item.contains("speaker"))
            {
                return Result<bool>::failure(make_error("Invalid stage JSON dialogue line: " + path_utf8(path)));
            }
            Line line{ item.at("speaker").get<int>(), {}, {}, item.value("music_before", 0), item.value("music_after", 0) };
            if (runtime_identities && line.speaker > 0)
            {
                if (!item.contains("runtime_speaker") || !item.at("runtime_speaker").is_number_integer())
                {
                    return Result<bool>::failure(make_error("Missing imported dialogue identity"));
                }
                const auto& speakerField = item.at("runtime_speaker");
                if (speakerField.is_number_unsigned() && speakerField.get<uint64_t>() > 32767)
                {
                    return Result<bool>::failure(make_error("Invalid imported dialogue identity"));
                }
                const auto speaker = speakerField.get<int64_t>();
                if (speaker < 16384 || speaker > 32767) { return Result<bool>::failure(make_error("Invalid imported dialogue identity")); }
                const auto local = runtimeRoles.find(line.speaker);
                if (local != runtimeRoles.end() && local->second != speaker)
                {
                    return Result<bool>::failure(make_error("Conflicting imported dialogue identity"));
                }
                line.imported_portrait = unsigned(line.speaker);
                line.speaker = int(speaker);
            }
            if (!read_text(item, "name", line.name) || !read_text(item, "text", line.text))
            {
                return Result<bool>::failure(make_error("Invalid stage JSON dialogue encoding: " + path_utf8(path)));
            }
            loaded[event].push_back(std::move(line));
        }
    }
    if (!json.at("map_id").is_number_unsigned() || !json.at("music").is_number_unsigned())
    {
        return Result<bool>::failure(make_error("Invalid stage JSON header: " + path_utf8(path)));
    }
    map_id = json.at("map_id").get<unsigned>();
    stage_music = json.at("music").get<unsigned>();
    if (json.contains("route") && json.at("route").is_object())
    {
        const auto& route = json.at("route");
        if (route.contains("next_stage") && route.at("next_stage").is_number_unsigned())
        {
            first_stage = route.at("next_stage").get<unsigned>();
        }
        if (route.contains("alternate_stage") && route.at("alternate_stage").is_number_unsigned())
        {
            alternate_stage = route.at("alternate_stage").get<unsigned>();
        }
    }
    if (json.contains("route") && json.at("route").is_object() && json.at("route").contains("interbattle_town_id")
        && json.at("route").at("interbattle_town_id").is_number_unsigned())
    {
        interbattle_town_id = json.at("route").at("interbattle_town_id").get<unsigned>();
    }
    if (json.contains("route") && json.at("route").is_object() && json.at("route").contains("fantasy_stage"))
    {
        if (!json.at("route").at("fantasy_stage").is_number_unsigned())
        {
            return Result<bool>::failure(make_error("Invalid fantasy stage route: " + path_utf8(path)));
        }
        fantasy_stage = json.at("route").at("fantasy_stage").get<unsigned>();
    }
    if (!read_text(json, "name", stage_name) || !read_text(json, "briefing", briefing))
    {
        return Result<bool>::failure(make_error("Invalid stage JSON text: " + path_utf8(path)));
    }
    if (json.contains("objectives"))
    {
        const auto& objectives = json.at("objectives");
        if (!objectives.is_object() || !objectives.contains("victory") || !objectives.contains("defeat")
            || !read_text(objectives, "victory", victory_objective) || !read_text(objectives, "defeat", defeat_objective))
        {
            return Result<bool>::failure(make_error("Invalid stage JSON objectives: " + path_utf8(path)));
        }
    }
    json_line_overrides_ = std::move(loaded);
    json_stage_loaded_ = true;
    return Result<bool>::success(true);
}

auto Events::line(size_t event, size_t index) const -> Line
{
    auto result = try_line(event, index);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto Events::try_load_opening_dialogue_override(const std::filesystem::path& path) -> Result<bool>
{
    if (!std::filesystem::exists(path))
    {
        opening_dialogue_override_.clear();
        return Result<bool>::success(false);
    }
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return Result<bool>::failure(make_error("Cannot open opening dialogue override: " + path_utf8(path)));
    }
    std::string text(std::istreambuf_iterator<char>(input), {});
    auto json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object())
    {
        return Result<bool>::failure(make_error("Invalid opening dialogue override format: " + path_utf8(path)));
    }
    auto load_lines = [&](const nlohmann::json& source, std::vector<Line>& destination) -> Result<bool>
    {
        if (!source.is_array())
        {
            return Result<bool>::failure(make_error("Missing opening dialogue event lines: " + path_utf8(path)));
        }
        std::vector<Line> loaded;
        for (const auto& item : source)
        {
            if (!item.is_object() || !item.contains("speaker"))
            {
                return Result<bool>::failure(make_error("Invalid opening dialogue override line: " + path_utf8(path)));
            }
            Line line{ item.at("speaker").get<int>(), {}, {} };
            line.music_before = item.value("music_before", 0);
            line.music_after = item.value("music_after", 0);
            auto read_text = [&](const char* text_key, const char* bytes_key, std::vector<uint8_t>& output) -> bool
            {
                if (item.contains(text_key) && item.at(text_key).is_string())
                {
                    const auto utf8 = item.at(text_key).get<std::string>();
                    return utf8_to_big5(utf8, output);
                }
                if (!item.contains(bytes_key) || !item.at(bytes_key).is_array()) { return false; }
                for (const auto& byte : item.at(bytes_key))
                {
                    if (!byte.is_number_unsigned() || byte.get<unsigned>() > 255) { return false; }
                    output.push_back(uint8_t(byte.get<unsigned>()));
                }
                return true;
            };
            if (!read_text("name", "name_bytes", line.name) || !read_text("text", "text_bytes", line.text))
            {
                return Result<bool>::failure(make_error("Invalid opening dialogue text encoding: " + path_utf8(path)));
            }
            loaded.push_back(std::move(line));
        }
        if (loaded.empty() || loaded.size() > 16) { return Result<bool>::failure(make_error("Invalid opening dialogue override line count")); }
        destination = std::move(loaded);
        return Result<bool>::success(true);
    };
    if (!json.contains("events") || !json.at("events").is_array() || json.at("events").size() < 2 || !json.at("events").at(0).contains("lines") || !json.at("events").at(1).contains("lines"))
    {
        return Result<bool>::failure(make_error("Missing opening dialogue event lines: " + path_utf8(path)));
    }
    auto dialogue = load_lines(json.at("events").at(0).at("lines"), opening_dialogue_override_);
    if (!dialogue) { return dialogue; }
    auto choices = load_lines(json.at("events").at(1).at("lines"), opening_choice_override_);
    if (!choices) { return choices; }
    if (opening_choice_override_.size() < 2) { return Result<bool>::failure(make_error("Opening dialogue override requires 2..16 choices")); }
    return Result<bool>::success(true);
}

auto Events::complete(size_t event) -> void
{
    try_record(event).value();
    const unsigned flag = completion_flag(event);
    if (event_types_.size() < event_count()) { event_types_.resize(event_count()); }
    event_types_[event] = 0;
    if (flag >= 1 && flag <= 80)
    {
        flags[flag - 1] = 1;
    }
}
}    //namespace s2ne
