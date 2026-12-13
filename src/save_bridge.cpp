#include "save_bridge.h"

namespace s2ne
{
auto SaveBridge::try_script_inventory(const Events& events, Save::State& state, size_t event) -> Result<bool>
{
    if (event >= events.event_count() || events.type(event) != 21 || events.condition(event) > 4)
    {
        return Result<bool>::failure(make_error("Invalid shared inventory script operation"));
    }
    const int item = events.event_word(event, 5);
    const unsigned mode = events.condition(event);
    if (mode == 4)
    {
        const auto amount = uint32_t(item);
        const auto balance = get(state.groups[0].metadata, 0, 4);
        put(state.groups[0].metadata, 0, amount < balance ? balance - amount : 0, 4);
        return Result<bool>::success(true);
    }
    auto& inventory = state.groups[mode == 2 ? 1 : 0].inventory;
    if (item < 1 || size_t(item) > inventory.size())
    {
        return Result<bool>::failure(make_error("Invalid shared inventory script item"));
    }
    auto& count = inventory[size_t(item - 1)];
    if (mode == 3) { return Result<bool>::success(count == 0); }
    if (!count) { return Result<bool>::success(false); }
    if (mode == 0) { --count; }
    return Result<bool>::success(true);
}

auto SaveBridge::try_transfer_carried_item(Events& events, Save::State& state, size_t event) -> Result<bool>
{
    if (event >= events.event_count() || events.type(event) != 18 || events.condition(event) != 0)
    {
        return Result<bool>::failure(make_error("Invalid carried-item transfer event"));
    }
    const int flag = events.event_word(event, 3), item = events.event_word(event, 5);
    if (flag < 1 || flag > 80 || item < 1 || size_t(item) > state.groups[0].inventory.size())
    {
        return Result<bool>::failure(make_error("Invalid carried-item transfer operands"));
    }
    if (!events.flags[size_t(flag - 1)]) { return Result<bool>::success(false); }
    const auto find = [&](int id, bool mainOnly) -> Events::Unit*
    {
        for (bool hostile : { false, true })
        {
            if (mainOnly && hostile) { break; }
            for (auto& unit : events.units)
            {
                if (int(unit.id) == id && unit.hostile() == hostile && (unit.status_flags & 0x80) && !(unit.status_flags & 0x20)) { return &unit; }
            }
        }
        return nullptr;
    };
    auto* source = find(events.event_word(event, 7), false);
    if (!source || !find(events.event_word(event, 9), true)) { return Result<bool>::success(false); }
    if (!source->carried_items) { return Result<bool>::failure(make_error("Carried-item transfer source inventory unavailable")); }
    const auto slot = std::find(source->carried_items->begin(), source->carried_items->end(), unsigned(item));
    if (slot == source->carried_items->end()) { return Result<bool>::success(false); }
    unsigned group = source->hostile() ? 1 : 0;
    size_t index = 0;
    for (const auto& unit : events.units)
    {
        if (&unit == source) { break; }
        if (unit.hostile() == source->hostile()) { ++index; }
    }
    if (index >= state.groups[group].units.size() || get(state.groups[group].units[index], 2) != source->id
        || get(state.groups[group].units[index], 4) != source->appearance || state.groups[group].carried_items.size() != state.groups[group].units.size()
        || state.groups[group].carried_items[index] != source->carried_items
        || state.groups[0].inventory[size_t(item - 1)] > 99)
    {
        return Result<bool>::failure(make_error("Carried-item transfer raw state mismatch"));
    }
    *slot = 0;
    std::copy(source->carried_items->begin(), source->carried_items->end(), source->initial_status.begin());
    state.groups[group].carried_items[index] = source->carried_items;
    auto& count = state.groups[0].inventory[size_t(item - 1)];
    if (count < 99) { ++count; }
    return Result<bool>::success(true);
}

auto SaveBridge::get(std::span<const uint8_t> b, size_t p, unsigned n) -> uint32_t
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i)
    {
        v |= uint32_t(b[p + i]) << (8 * i);
    }
    return v;
}

auto SaveBridge::signed_word(const Raw& r, size_t p) -> int { return int(int16_t(get(r, p))); }

auto SaveBridge::put(std::span<uint8_t> b, size_t p, uint32_t v, unsigned n) -> void
{
    for (unsigned i = 0; i < n; ++i)
    {
        b[p + i] = uint8_t(v >> (8 * i));
    }
}

auto SaveBridge::try_validate(const Save::State& raw) -> Result<bool>
{
    if (get(raw.globals_4f7cd0, 4, 4) > 1)
    {
        return Result<bool>::failure(make_error("Unsupported original save scene"));
    }
    if (get(raw.globals_4f7cd0, 0, 4) != 0)
    {
        return Result<bool>::failure(make_error("Unsupported original game mode"));
    }
    if (raw.globals_4f7cd0[28] < 1 || raw.globals_4f7cd0[28] > 5)
    {
        return Result<bool>::failure(make_error("Invalid saved difficulty"));
    }
    if (get(raw.globals_4f7cd0, 12, 4) < 1 || get(raw.globals_4f7cd0, 12, 4) > 0x7FFFFFFF)
    {
        return Result<bool>::failure(make_error("Invalid saved turn"));
    }
    for (const auto& group : raw.groups)
    {
        if (group.units.size() > Save::maximum_units)
        {
            return Result<bool>::failure(make_error("Original saved group exceeds runtime capacity"));
        }
        if (!group.carried_items.empty() && group.carried_items.size() != group.units.size())
        {
            return Result<bool>::failure(make_error("Saved carried inventories do not match army roster"));
        }
    }
    return Result<bool>::success(true);
}

auto SaveBridge::validate(const Save::State& raw) -> void
{
    auto result = try_validate(raw);
    if (!result)
    {
        fatal(result.error());
    }
}

auto SaveBridge::decode_unit(const Raw& r, Events::Unit& u) -> void
{
    u.ending_kills = get(r, 0x1F);
    u.ending_losses = get(r, 0x21);
    u.ending_combat_value = signed_word(r, 0x132);
    u.retreat_role14 = signed_word(r, 0x0E);
    u.ai_role10 = signed_word(r, 0x0A);
    u.persistent_role6 = signed_word(r, 6);
    for (size_t i = 0; i < u.relationships.size(); ++i)
    {
        u.relationships[i] = int(int8_t(r[0x142 + i]));
    }
    u.id = get(r, 2);
    u.appearance = get(r, 4);
    u.x = int(int32_t(get(r, 0x23, 4)));
    u.y = int(int32_t(get(r, 0x27, 4)));
    u.name.clear();
    for (size_t p = 0x10; p < 0x23 && r[p]; ++p)
    {
        u.name.push_back(r[p]);
    }
    u.direction = r[0x2B] & 3;
    u.animation_action = r[0x2B] >> 2;
    u.action_state = r[0x2D];
    u.allegiance_tag = r[0x2E];
    u.runtime_role_selector = r[0x2F];
    // Saved records already belong to the live army; source arrival selectors
    // are not serialized at +A/+C (those are separate original role words).
    u.first_turn = 1;
    u.last_turn = 0;
    u.set_flags30(get(r, 0x30, 4));
    u.status34 = r[0x34];
    u.status3c = r[0x3C];
    u.status3d = r[0x3D];
    u.status3e = r[0x3E];
    u.status3f = r[0x3F];
    u.status39 = r[0x39];
    u.action_status_runtime.emplace();
    std::copy_n(r.begin(), 0x13A, u.action_status_runtime->begin());
    u.effect_state_5f8.reset();
    u.level = signed_word(r, 0xB5);
    u.max_hp = signed_word(r, 0xB7);
    u.max_mp = signed_word(r, 0xB9);
    u.max_st = signed_word(r, 0xBB);
    u.max_sp = signed_word(r, 0xBD);
    u.base_action_points = signed_word(r, 0xBF);
    u.strikeback = signed_word(r, 0xC1);
    u.attack_limit = signed_word(r, 0xC3);
    u.defense_limit = signed_word(r, 0xC5);
    u.fencing = signed_word(r, 0xC7);
    u.base_tactics = signed_word(r, 0xC9);
    u.tactics = signed_word(r, 0x138);
    u.experience_threshold = get(r, 0x111);
    u.experience = get(r, 0x113);
    u.abilities = get(r, 0x115, 4);
    u.kind_attribute = r[0x123];
    u.hp = signed_word(r, 0x124);
    u.mp = signed_word(r, 0x126);
    u.st = signed_word(r, 0x128);
    u.sp = signed_word(r, 0x12A);
    u.max_action_points = signed_word(r, 0x12C);
    u.action_points = signed_word(r, 0x12E);
    u.carry_points = signed_word(r, 0x130);
    u.attack = signed_word(r, 0x134);
    u.defense = signed_word(r, 0x136);
    for (size_t i = 0; i < 6; ++i)
    {
        u.equipment[i] = get(r, 0xCB + 2 * i);
        u.weapon_proficiency[i] = get(r, 0xD7 + 2 * i);
    }
    for (size_t i = 0; i < 11; ++i)
    {
        u.learned[i] = get(r, 0xFB + 2 * i);
        u.learned_proficiency[i] = get(r, 0xE3 + 2 * i);
    }
    u.special_proficiency = get(r, 0xF9);
    u.physical_kill_xp = get(r, 0x119);
    for (size_t i = 0; i < 4; ++i)
    {
        u.initial_status[i] = get(r, 0x11B + 2 * i);
        u.equipment_stat_deltas[i] = signed_word(r, 0x13A + 2 * i);
    }
    u.movement_pose = false;
    u.movement_frame = 0;
}

auto SaveBridge::try_patch_unit(Raw& r, const Events::Unit& u) -> Result<bool>
{
    std::optional<Error> error;
    auto w = [&](size_t p, int value)
    {
        if (value < -32768 || value > 32767)
        {
            if (!error)
            {
                error = make_error("Unit stat exceeds original signed WORD");
            }
            return;
        }
        put(r, p, uint16_t(value));
    };
    auto uw = [&](size_t p, unsigned value)
    {
        if (value > 65535)
        {
            if (!error)
            {
                error = make_error("Unit value exceeds original WORD");
            }
            return;
        }
        put(r, p, value);
    };
    if (u.movement_pose)
    {
        return Result<bool>::failure(make_error("Cannot save during a native movement animation"));
    }
    if (u.name.size() > 18 || u.direction > 3 || u.animation_action > 63 || u.status_flags > 255 || u.allegiance_tag > 255 || u.kind_attribute > 255)
    {
        return Result<bool>::failure(make_error("Unit field exceeds original save representation"));
    }
    std::vector<uint8_t> old;
    for (size_t p = 0x10; p < 0x23 && r[p]; ++p)
    {
        old.push_back(r[p]);
    }
    if (old != u.name)
    {
        std::copy(u.name.begin(), u.name.end(), r.begin() + 0x10);
        r[0x10 + u.name.size()] = 0;
    }
    put(r, 0x23, uint32_t(u.x), 4);
    put(r, 0x27, uint32_t(u.y), 4);
    r[0x2B] = uint8_t(u.direction | (u.animation_action << 2));
    if (u.action_status_runtime)
    {
        std::copy(u.action_status_runtime->begin() + 0x38, u.action_status_runtime->begin() + 0xA0, r.begin() + 0x38);
    }
    if (u.status39 && !u.action_status_runtime)
    {
        r[0x39] = *u.status39;
    }
    r[0x2D] = u.action_state;
    r[0x2E] = uint8_t(u.allegiance_tag);
    put(r, 0x30, u.flags30(), 4);
    r[0x34] = u.status34;
    r[0x3C] = u.status3c;
    if (!u.action_status_runtime)
    {
        r[0x3D] = u.status3d;
        r[0x3E] = u.status3e;
        r[0x3F] = u.status3f;
    }
    if (u.runtime_role_selector > 255)
    {
        return Result<bool>::failure(make_error("Original role selector exceeds BYTE"));
    }
    r[0x2F] = uint8_t(u.runtime_role_selector);
    w(6, u.persistent_role6);
    w(0x0E, u.retreat_role14);
    if (u.ai_role10 >= 0)
    {
        w(0x0A, u.ai_role10);
    }
    if (u.action_status_runtime)
    {
        r[0x0C] = u.action_status_runtime->at(0x0C);
        r[0x0D] = u.action_status_runtime->at(0x0D);
    }
    for (size_t i = 0; i < u.relationships.size(); ++i)
    {
        if (u.relationships[i] < -128 || u.relationships[i] > 127)
        {
            return Result<bool>::failure(make_error("Original relationship exceeds signed BYTE"));
        }
        r[0x142 + i] = uint8_t(u.relationships[i]);
    }
    // +A/+C preserve original source20/22 role words, not arrival51/52.
    w(0xB5, u.level);
    w(0xB7, u.max_hp);
    w(0xB9, u.max_mp);
    w(0xBB, u.max_st);
    w(0xBD, u.max_sp);
    w(0xBF, u.base_action_points);
    w(0xC1, u.strikeback);
    w(0xC3, u.attack_limit);
    w(0xC5, u.defense_limit);
    w(0xC7, u.fencing);
    w(0xC9, u.base_tactics);
    w(0x138, u.tactics);
    uw(0x111, u.experience_threshold);
    uw(0x113, u.experience);
    put(r, 0x115, u.abilities, 4);
    r[0x123] = uint8_t(u.kind_attribute);
    w(0x124, u.hp);
    w(0x126, u.mp);
    w(0x128, u.st);
    w(0x12A, u.sp);
    w(0x12C, u.max_action_points);
    w(0x12E, u.action_points);
    w(0x130, u.carry_points);
    w(0x134, u.attack);
    w(0x136, u.defense);
    if (u.ending_combat_value)
    {
        w(0x132, *u.ending_combat_value);
    }
    uw(0x1F, u.ending_kills);
    uw(0x21, u.ending_losses);
    for (size_t i = 0; i < 6; ++i)
    {
        uw(0xCB + 2 * i, u.equipment[i]);
        uw(0xD7 + 2 * i, u.weapon_proficiency[i]);
    }
    for (size_t i = 0; i < 11; ++i)
    {
        uw(0xFB + 2 * i, u.learned[i]);
        uw(0xE3 + 2 * i, u.learned_proficiency[i]);
    }
    uw(0xF9, u.special_proficiency);
    uw(0x119, u.physical_kill_xp);
    for (size_t i = 0; i < 4; ++i)
    {
        uw(0x11B + 2 * i, u.initial_status[i]);
        w(0x13A + 2 * i, u.equipment_stat_deltas[i]);
    }
    if (error)
    {
        return Result<bool>::failure(std::move(*error));
    }
    return Result<bool>::success(true);
}

auto SaveBridge::patch_unit(Raw& record, const Events::Unit& unit) -> void
{
    auto result = try_patch_unit(record, unit);
    if (!result)
    {
        fatal(result.error());
    }
}

auto SaveBridge::grant_scripted_item(Save::State& candidate, unsigned item) -> void
{
    auto& inventory = candidate.groups[0].inventory;
    if (item == 0 || item > inventory.size()) { return; }
    auto& count = inventory[item - 1];
    if (count < 99) { ++count; }
}

auto SaveBridge::order_third_route_roster(Save::State& state) -> void
{
    auto& units = state.groups[0].units;
    const unsigned stage = get(state.globals_4f7cd0, 8, 4);
    if (stage >= 201 && stage <= 312)
    {
        auto heroine = std::find_if(units.begin(), units.end(), [](const auto& record)
            {
                return get(record, 2) == 1;
            });
        if (units.size() > 1 && heroine != units.end() && heroine != units.begin())
        {
            auto& carried = state.groups[0].carried_items;
            if (!carried.empty())
            {
                const size_t index = size_t(heroine - units.begin());
                std::rotate(carried.begin() + 1, carried.begin() + index, carried.begin() + index + 1);
            }
            std::rotate(units.begin() + 1, heroine, heroine + 1);
        }
    }
    for (size_t i = 0; i < units.size(); ++i) { put(units[i], 0, unsigned(i + 1)); }
}

auto SaveBridge::compact_interbattle_members(Save::State& state) -> void
{
    if (state.battle_context()) { return; }
    auto& units = state.groups[0].units;
    // 原410478先44A4A9：WORD8==1且死亡或非离队保留者清职业，再44A662删除并重排序号。
    for (size_t i = units.size(); i > 0; --i)
    {
        const auto& record = units[i - 1];
        if (get(record, 8) == 1 && ((record[0x33] & 0x20) || !(record[0x33] & 0x40)))
        {
            units.erase(units.begin() + i - 1);
            auto& carried = state.groups[0].carried_items;
            if (!carried.empty()) { carried.erase(carried.begin() + i - 1); }
        }
    }
    order_third_route_roster(state);
}

auto SaveBridge::try_restore(const std::filesystem::path& root, const Save::State& input,
    const std::optional<std::filesystem::path>& imported_directory) -> Result<Restored>
{
    auto raw = input;
    auto valid = try_validate(raw);
    if (!valid)
    {
        return Result<Restored>::failure(valid.error());
    }
    compact_interbattle_members(raw);
    auto created = Events::create(root, raw.globals_4f7cd0[28]);
    if (!created)
    {
        return Result<Restored>::failure(created.error());
    }
    auto events = std::move(created).value();
    const unsigned stage = get(raw.globals_4f7cd0, 8, 4);
    if (imported_directory && !is_fourth_stage(stage))
    {
        return Result<Restored>::failure(make_error("Imported save restoration requires a fourth-campaign stage"));
    }
    auto loaded = imported_directory ? events.try_import_stage(*imported_directory, stage) : events.try_load_stage(stage);
    if (!loaded)
    {
        return Result<Restored>::failure(loaded.error());
    }
    events.camera_step_delay = int32_t(get(raw.settings_4f7cf0, 0, 4));
    unsigned chains = get(raw.value_4f705c, 0, 4);
    if (chains > 20)
    {
        return Result<Restored>::failure(make_error("Invalid saved dynamic object chain count"));
    }
    // 旧 S1 存档从未写入宝箱表；已拾完的新存档仍保留非零槽数。
    if (!events.s1_rules || chains)
    {
        events.dynamic_object_chains.resize(chains);
        for (size_t i = 0; i < chains; ++i)
        {
            for (size_t j = 0; j < 4; ++j)
            {
                events.dynamic_object_chains[i][j] = get(raw.words_4f6fbc, (i * 4 + j) * 2, 2);
            }
        }
    }
    events.army_status = std::array{ raw.groups[0].status, raw.groups[1].status };
    events.army_modes = std::array{ get(raw.groups[0].metadata, 4, 4), get(raw.groups[1].metadata, 4, 4) };
    const auto stage_templates = events.units;
    const bool migrate_dr_spells = events.dr_rules && stage >= 1 && stage <= 103 && !raw.dr_spell_slots_normalized && !imported_directory;
    events.units.clear();
    for (unsigned group = 0; group < 2; ++group)
    {
        size_t carriedIndex = 0;
        for (auto& record : raw.groups[group].units)
        {
            Events::Unit u{};
            decode_unit(record, u);
            if (!raw.groups[group].carried_items.empty())
            {
                u.carried_items = raw.groups[group].carried_items.at(carriedIndex);
                if (u.carried_items) { std::copy(u.carried_items->begin(), u.carried_items->end(), u.initial_status.begin()); }
            }
            ++carriedIndex;
            // +8 is the original AI/control class; group supplies allegiance.
            // Preserve the other role words in raw state instead of inventing stage behaviors.
            int ai = signed_word(record, 8);
            if (ai < 0 || ai > 1)
            {
                return Result<Restored>::failure(make_error("Unsupported original saved control class"));
            }
            int restoredBehavior;
            if (group == 1) { restoredBehavior = 2; }
            else if (ai) { restoredBehavior = 1; }
            else
            {
                restoredBehavior = 0;
            }

            u.behavior = restoredBehavior;
            u.appearance = events.class_for_control(u.appearance, u.controllable());
            put(record, 4, u.appearance);
            if (migrate_dr_spells && !(u.status_flags & 0x10))
            {
                // Only migrate an intact legacy loadout that matches the current stage role.
                const Events::Unit* source = nullptr;
                for (const auto& candidate : stage_templates)
                {
                    if (candidate.id != u.id || candidate.name != u.name || candidate.appearance != u.appearance
                        || candidate.hostile() != u.hostile() || candidate.controllable() != u.controllable()) { continue; }
                    if (source && (source->legacy_dr_learned != candidate.legacy_dr_learned || source->learned != candidate.learned))
                    {
                        source = nullptr;
                        break;
                    }
                    source = &candidate;
                }
                if (source && source->legacy_dr_learned && u.learned == *source->legacy_dr_learned)
                {
                    u.learned = source->learned;
                    for (size_t i = 0; i < u.learned.size(); ++i)
                    {
                        if (u.learned[i] & ~(*source->legacy_dr_learned)[i]) { u.learned_proficiency[i] = std::max(u.learned_proficiency[i], source->learned_proficiency[i]); }
                        put(record, 0xFB + 2 * i, u.learned[i]);
                        put(record, 0xE3 + 2 * i, u.learned_proficiency[i]);
                    }
                }
            }
            if (events.stage >= 201 && (group == 1 || ai == 1))
            {
                auto source = std::find_if(stage_templates.begin(), stage_templates.end(), [&](const auto& unit)
                    {
                        return unit.id == u.id && unit.appearance == u.appearance && unit.hostile() == (group == 1);
                    });
                if (source != stage_templates.end() && u.max_hp < source->max_hp)
                {
                    u.max_hp = std::max(source->max_hp, u.hp);
                    if (u.action_status_runtime) { put(*u.action_status_runtime, 0xB7, uint16_t(u.max_hp)); }
                }
            }
            auto resources = events.try_restore_unit_resources(u);
            if (!resources)
            {
                return Result<Restored>::failure(resources.error());
            }
            events.units.push_back(std::move(u));
        }
    }
    if (raw.battle_context())
    {
        auto states = events.try_restore_event_states(raw.event_states);
        if (!states)
        {
            return Result<Restored>::failure(states.error());
        }
    }
    events.flags = raw.flags_4f7d10;
    if (events.dr_rules && stage == 37 && raw.battle_context() && !events.flags[30] && !events.flags[31])
    {
        // 旧版换关误清分支旗标。仅在雪儿的同调石已经入库时，用紫色同调石重建开门分支。
        constexpr size_t green_stone = 501, purple_stone = 502;
        const auto& inventory = raw.groups[0].inventory;
        if (inventory.size() >= purple_stone && inventory[green_stone - 1])
        {
            const size_t alarm_flag = inventory[purple_stone - 1] ? 32 : 31;
            events.flags[alarm_flag - 1] = 1;
        }
    }
    events.script_statistics = raw.script_statistics;
    events.victory_media = raw.victory_media;
    events.script_route = int32_t(get(raw.globals_4f7cd0, 0x10, 4));
    events.campaign_currencies = std::array<int32_t, 2>{ int32_t(get(raw.stage_4fb478, 0, 4)), int32_t(get(raw.stage_4fb478, 4, 4)) };
    events.ending_statistics = std::array<int32_t, 5>{ int32_t(get(raw.stage_4fb478, 8, 4)), int32_t(int8_t(raw.globals_4f7cd0[28])), int32_t(get(raw.stage_4fb478, 0, 4)), int32_t(get(raw.stage_4fb478, 4, 4)), int32_t(get(raw.groups[0].metadata, 8, 4)) };
    if (migrate_dr_spells) { raw.dr_spell_slots_normalized = true; }
    return Result<Restored>::success({ std::move(events), get(raw.globals_4f7cd0, 12, 4), restored_camera, std::move(raw) });
}

auto SaveBridge::restore(const std::filesystem::path& root, const Save::State& raw) -> Restored
{
    auto result = try_restore(root, raw);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto SaveBridge::try_capture_promotion(const Events& events, unsigned turn, std::pair<int, int> camera,
    const Save::State& baseline, size_t selected, unsigned source_kind,
    std::span<const uint8_t> inventory, uint8_t army_metadata) -> Result<Save::State>
{
    auto valid = try_validate(baseline);
    if (!valid)
    {
        return Result<Save::State>::failure(valid.error());
    }
    if (selected >= baseline.groups[0].units.size() || selected >= events.units.size())
    {
        return Result<Save::State>::failure(make_error("Promotion requires original allied unit identity"));
    }
    const auto& old = baseline.groups[0].units[selected];
    const auto& unit = events.units[selected];
    if (get(old, 2) != unit.id || get(old, 4) != source_kind || unit.appearance == source_kind || unit.hostile())
    {
        return Result<Save::State>::failure(make_error("Stale original promotion identity"));
    }
    if (inventory.size() != baseline.groups[0].inventory.size())
    {
        return Result<Save::State>::failure(make_error("Promotion requires complete original inventory"));
    }
    auto staged = baseline;
    put(staged.groups[0].units[selected], 4, unit.appearance);
    staged.groups[0].inventory.assign(inventory.begin(), inventory.end());
    staged.groups[0].metadata[4] = army_metadata;
    auto captured = try_capture(events, turn, camera, &staged);
    if (!captured) { return captured; }
    captured.value().groups[0].metadata[4] = army_metadata;
    return captured;
}

auto SaveBridge::try_capture(const Events& events, unsigned turn, std::pair<int, int> camera,
    const Save::State* baseline) -> Result<Save::State>
{
    if (!baseline)
    {
        return Result<Save::State>::failure(make_error("Fresh original save requires complete original raw state; unknown globals/inventory cannot be invented"));
    }
    auto valid = try_validate(*baseline);
    if (!valid)
    {
        return Result<Save::State>::failure(valid.error());
    }
    (void)camera;    // Original intentionally reconstructs the camera instead of serializing it.
    if (!turn || turn > 0x7FFFFFFF)
    {
        return Result<Save::State>::failure(make_error("Invalid original turn"));
    }
    if (events.stage != get(baseline->globals_4f7cd0, 8, 4) || events.difficulty != baseline->globals_4f7cd0[28])
    {
        return Result<Save::State>::failure(make_error("Stage/difficulty changed without original full-state transition"));
    }
    auto result = *baseline;
    if (events.army_modes)
    {
        for (size_t group = 0; group < 2; ++group) { put(result.groups[group].metadata, 4, (*events.army_modes)[group], 4); }
    }
    if (events.army_status)
    {
        for (size_t group = 0; group < 2; ++group) { result.groups[group].status = (*events.army_status)[group]; }
    }
    size_t index = 0;
    for (unsigned group = 0; group < 2; ++group)
    {
        std::vector<std::optional<std::array<uint16_t, 4>>> carried;
        bool hasCarried = false;
        for (auto& record : result.groups[group].units)
        {
            if (index >= events.units.size())
            {
                return Result<Save::State>::failure(make_error("Native unit set no longer matches raw save"));
            }
            const auto& u = events.units[index++];
            carried.push_back(u.carried_items);
            hasCarried |= u.carried_items.has_value();
            const unsigned expectedClass = events.class_for_control(get(record, 4), u.controllable());
            if (u.id != get(record, 2) || u.appearance != expectedClass || (group == 1) != u.hostile())
            {
                return Result<Save::State>::failure(make_error("Native unit identity/order/group changed: slot=" + std::to_string(index - 1)
                    + " raw=" + std::to_string(get(record, 2)) + "/" + std::to_string(get(record, 4)) + "/" + std::to_string(group)
                    + " live=" + std::to_string(u.id) + "/" + std::to_string(u.appearance) + "/" + std::to_string(unsigned(u.hostile()))));
            }
            put(record, 4, expectedClass);
            auto patched = try_patch_unit(record, u);
            if (!patched)
            {
                return Result<Save::State>::failure(patched.error());
            }
        }
        if (hasCarried) { result.groups[group].carried_items = std::move(carried); }
        else
        {
            result.groups[group].carried_items.clear();
        }
    }
    if (index != events.units.size())
    {
        return Result<Save::State>::failure(make_error("Native unit set no longer matches raw save"));
    }
    if (events.campaign_currencies)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            put(result.stage_4fb478, i * 4, uint32_t((*events.campaign_currencies)[i]), 4);
        }
    }
    if (events.dynamic_object_chains.size() > 20)
    {
        return Result<Save::State>::failure(make_error("Invalid dynamic object chain count"));
    }
    put(result.value_4f705c, 0, unsigned(events.dynamic_object_chains.size()), 4);
    for (size_t i = 0; i < events.dynamic_object_chains.size(); ++i)
    {
        for (size_t j = 0; j < 4; ++j)
        {
            put(result.words_4f6fbc, (i * 4 + j) * 2, events.dynamic_object_chains[i][j], 2);
        }
    }
    result.flags_4f7d10 = events.flags;
    result.script_statistics = events.script_statistics;
    result.victory_media = events.victory_media;
    result.event_states.clear();
    if (result.battle_context()) { result.event_states = events.save_event_states(); }
    if (!events.json_stage_loaded_ && result.event_states.size() != baseline->event_states.size())
    {
        return Result<Save::State>::failure(make_error("Stage event set changed"));
    }
    put(result.globals_4f7cd0, 12, turn, 4);
    if (events.script_route) { put(result.globals_4f7cd0, 0x10, uint32_t(*events.script_route), 4); }
    return Result<Save::State>::success(std::move(result));
}

auto SaveBridge::capture(const Events& events, unsigned turn, std::pair<int, int> camera, const Save::State* baseline) -> Save::State
{
    auto result = try_capture(events, turn, camera, baseline);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto SaveBridge::capture_promotion(const Events& events, unsigned turn, std::pair<int, int> camera, const Save::State& baseline, size_t selected, unsigned source_kind, std::span<const uint8_t> inventory, uint8_t metadata) -> Save::State
{
    auto result = try_capture_promotion(events, turn, camera, baseline, selected, source_kind, inventory, metadata);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}
}    //namespace s2ne
