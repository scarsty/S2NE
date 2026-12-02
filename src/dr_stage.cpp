#include "dr_stage.h"
#include "battle.h"
#include "map.h"

namespace s2ne
{
namespace
{
void put_dr_number(std::vector<uint8_t>& bytes, size_t offset, unsigned value, unsigned size)
{
    for (unsigned i = 0; i < size; ++i) { bytes.at(offset + i) = uint8_t(value >> (i * 8)); }
}
auto dr_equipment(std::span<const uint8_t> source) -> Result<std::vector<uint8_t>>
{
    ResourceReader reader(source);
    const unsigned count = reader.number(0);
    if (!reader.extent(2, size_t(count) * 31)) { return Result<std::vector<uint8_t>>::failure(reader.error()); }
    std::vector<uint8_t> result(2 + size_t(count) * 38);
    put_dr_number(result, 0, count, 2);
    for (unsigned i = 0; i < count; ++i)
    {
        const size_t p = 2 + size_t(i) * 31, q = 2 + size_t(i) * 38;
        std::copy_n(source.begin() + p, 22, result.begin() + q);
        result[q + 24] = source[p + 23];
        result[q + 25] = source[p + 24];
        result[q + 30] = 1;
    }
    return Result<std::vector<uint8_t>>::success(std::move(result));
}
}    //namespace

auto load_dr_illustration(const std::filesystem::path& root, unsigned id) -> Result<std::vector<uint8_t>>
{
    auto loaded = ResourceBundle(root).try_dr_entry(2, 30 + id);
    if (!loaded) { return Result<std::vector<uint8_t>>::failure(loaded.error()); }
    const auto& bytes = loaded.value();
    ResourceReader reader(bytes);
    if (bytes.size() < 897 || reader.number(0, 1) != 10 || reader.number(1, 1) != 5 || reader.number(2, 1) != 1
        || reader.number(3, 1) != 8 || reader.number(65, 1) != 1 || reader.number(4) != 0 || reader.number(6) != 0
        || reader.number(8) != 639 || reader.number(10) != 479 || reader.number(66) < 640 || bytes[bytes.size() - 769] != 12)
    {
        return Result<std::vector<uint8_t>>::failure(make_error("Unsupported DOS illustration PCX"));
    }
    const size_t stride = reader.number(66), palette = bytes.size() - 768, end = palette - 1;
    size_t p = 128, cursor = 0;
    const size_t pixels = stride * 480;
    std::vector<uint8_t> image(640 * 480 * 4);
    while (cursor < pixels)
    {
        if (p >= end) { return Result<std::vector<uint8_t>>::failure(make_error("Truncated DOS illustration PCX")); }
        unsigned value = bytes[p++], count = 1;
        if ((value & 0xC0) == 0xC0)
        {
            count = value & 63;
            if (!count || p >= end) { return Result<std::vector<uint8_t>>::failure(make_error("Invalid DOS PCX run")); }
            value = bytes[p++];
        }
        if (count > pixels - cursor) { return Result<std::vector<uint8_t>>::failure(make_error("DOS PCX run exceeds image")); }
        for (unsigned i = 0; i < count; ++i, ++cursor)
        {
            const size_t x = cursor % stride, y = cursor / stride;
            if (x >= 640) { continue; }
            const size_t target = (y * 640 + x) * 4;
            std::copy_n(bytes.begin() + palette + value * 3, 3, image.begin() + target);
            image[target + 3] = 255;
        }
    }
    return Result<std::vector<uint8_t>>::success(std::move(image));
}

DrBattleScript::DrBattleScript(const DrStage& stage) : events_(stage.events), story_(stage.id >= 101)
{
    for (const auto& raw : stage.units)
    {
        std::array<unsigned, 4> items{};
        for (unsigned i = 0; i < items.size(); ++i) { items[i] = s2ne::word(raw, 52 + i * 2); }
        inventories_.emplace_back(s2ne::word(raw, 0), items);
    }
}

auto DrBattleScript::item_count(unsigned item) const -> unsigned
{
    return item > 0 && item <= stock_.size() ? stock_[item - 1] : 0;
}

auto DrBattleScript::outcome(const Events& events, const Battle& battle) const -> Outcome
{
    if (busy() || battle.hostile_actions_active() || battle.combat_feedback_active() || battle.animating_movement()) { return Outcome::ongoing; }
    for (unsigned id : { 1u, 2u, 5u })
    {
        const auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
            {
                return unit.id == id;
            });
        if (role == events.units.end() || role->hp <= 0) { return Outcome::defeat; }
    }
    const auto hero = std::find_if(events.units.begin(), events.units.end(), [](const auto& unit)
        {
            return unit.id == 1;
        });
    if (events.flags[0])
    {
        for (const auto& exit : battle.object_cells(6))
        {
            if (hero->x == exit.x && hero->y == exit.y) { return Outcome::victory; }
        }
    }
    return Outcome::ongoing;
}

auto DrBattleScript::dialogue() const -> const DrStage::DialogueLine*
{
    if (!pending_) { return nullptr; }
    const auto& lines = events_.at(*pending_).lines;
    return line_ < lines.size() ? &lines[line_] : nullptr;
}

auto DrBattleScript::busy() const -> bool { return pending_.has_value() || moving_actor_.has_value() || acting_actor_.has_value(); }

auto DrBattleScript::finished() const -> bool
{
    return !busy() && std::none_of(events_.begin(), events_.end(), [](const auto& event)
               {
                   return event.type != 0;
               });
}

auto DrBattleScript::complete(Events& events, size_t index) -> void
{
    const auto flag = events_.at(index).completion_flag;
    if (flag && flag <= events.flags.size()) { events.flags[flag - 1] = 1; }
    if (flag == 7)
    {
        for (auto& unit : events.units)
        {
            if (unit.hostile()) { unit.status_flags &= ~0x80u; }
        }
    }
    events_.at(index).type = 0;
    pending_.reset();
    line_ = 0;
}

auto DrBattleScript::confirm(Events& events) -> void
{
    if (!dialogue()) { return; }
    if (++line_ == events_.at(*pending_).lines.size()) { complete(events, *pending_); }
}

auto DrBattleScript::tick(Events& events, Battle& battle, unsigned milliseconds) -> Result<bool>
{
    if (pending_) { return Result<bool>::success(false); }
    if (acting_actor_)
    {
        auto& role = events.units.at(*acting_actor_);
        action_elapsed_ += milliseconds;
        if (action_elapsed_ / 120 < action_frames_)
        {
            role.movement_frame = action_elapsed_ / 120;
            return Result<bool>::success(false);
        }
        role.movement_pose = false;
        role.movement_frame = 0;
        role.animation_action = 0;
        complete(events, *acting_event_);
        acting_event_.reset();
        acting_actor_.reset();
    }
    if (moving_actor_)
    {
        movement_.tick(battle, milliseconds);
        movement_.apply(events.units.at(*moving_actor_));
        if (movement_.active()) { return Result<bool>::success(false); }
        moving_actor_.reset();
    }
    if (battle.hostile_actions_active() || battle.combat_feedback_active() || battle.animating_movement()) { return Result<bool>::success(false); }
    const bool new_turn = announced_turn_ != battle.turn();
    for (size_t i = 0; i < events_.size(); ++i)
    {
        auto& event = events_[i];
        const auto& args = event.operands;
        const bool flag = args[0] > 0 && unsigned(args[0]) <= events.flags.size() && events.flags[size_t(args[0] - 1)] != 0;
        bool trigger = event.type == 1 && new_turn && args[0] == int(battle.turn());
        if (story_ && flag && (event.type == 16 || event.type == 17))
        {
            for (unsigned j = 1; j < args.size(); ++j)
            {
                if (!args[j]) { continue; }
                auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
                    {
                        return unit.id == unsigned(args[j]);
                    });
                if (role == events.units.end()) { return Result<bool>::failure(make_error("DOS story role not found")); }
                if (event.type == 16)
                {
                    role->first_turn = 0;
                    role->last_turn = 255;
                    role->status_flags |= 0x80;
                }
                else
                {
                    role->status_flags &= ~0x80u;
                }
            }
            trigger = true;
        }
        if (event.type == 7) { trigger = flag; }
        if (event.type == 2)
        {
            trigger = std::any_of(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    return unit.hp <= 0 && (args[0] == 0 || unit.id == unsigned(args[0]))
                        && std::find(dead_roles_.begin(), dead_roles_.end(), unit.id) == dead_roles_.end();
                });
        }
        if (event.type == 9)
        {
            auto first = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    return unit.id == unsigned(args[1]);
                });
            auto second = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    return unit.id == unsigned(args[2]);
                });
            if (first != events.units.end() && second != events.units.end() && first->present(battle.turn()) && second->present(battle.turn()))
            {
                const int dx = first->x * 2 + (first->y & 1) - second->x * 2 - (second->y & 1);
                const int dy = first->y - second->y;
                const int elevation = battle.cell({ first->x, first->y }).elevation - battle.cell({ second->x, second->y }).elevation;
                trigger = std::abs(dx) == 1 && std::abs(dy) == 1 && std::abs(elevation) <= 3;
            }
        }
        if (event.type == 20 && flag)
        {
            const auto donor = std::find_if(inventories_.begin(), inventories_.end(), [&](const auto& entry)
                {
                    return entry.first == unsigned(args[2]);
                });
            const auto recipient = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    return unit.id == unsigned(args[3]) && unit.allegiance_tag == 0;
                });
            if (donor != inventories_.end() && recipient != events.units.end())
            {
                const auto item = std::find(donor->second.begin(), donor->second.end(), unsigned(args[1]));
                if (item != donor->second.end())
                {
                    if (args[1] <= 0 || unsigned(args[1]) > stock_.size()) { return Result<bool>::failure(make_error("Invalid DOS script inventory item")); }
                    *item = 0;
                    stock_[size_t(args[1] - 1)] = std::min(99u, stock_[size_t(args[1] - 1)] + 1);
                    trigger = true;
                }
            }
        }
        if (event.type == 18 || event.type == 19)
        {
            if (!flag) { continue; }
            const auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    return unit.id == unsigned(args[1]);
                });
            if (role == events.units.end()) { return Result<bool>::failure(make_error("DOS script role not found")); }
            if (event.type == 18)
            {
                if (!movement_.begin(battle, *role, { args[2], args[3] }, events.movement_class(*role)))
                {
                    return Result<bool>::failure(make_error("DOS scripted movement route unavailable"));
                }
                moving_actor_ = size_t(role - events.units.begin());
                movement_.apply(*role);
                complete(events, i);
                return Result<bool>::success(true);
            }
            if (args[2] == 6)
            {
                role->direction = unsigned(args[3]) & 3;
                role->animation_action = 1;
                action_frames_ = battle.scripted_frame_count(*role, role->direction);
                if (!action_frames_) { return Result<bool>::failure(make_error("Missing DOS scripted action frames")); }
                role->movement_pose = true;
                role->movement_frame = 0;
                action_elapsed_ = 0;
                acting_actor_ = size_t(role - events.units.begin());
                acting_event_ = i;
                return Result<bool>::success(true);
            }
            else if (args[2] == 13)
            {
                role->direction = unsigned(args[3]) & 3;
                role->animation_action = 0;
                role->movement_frame = 0;
                trigger = true;
            }
            else
            {
                return Result<bool>::failure(make_error("Unsupported DOS scripted role action " + std::to_string(args[2])));
            }
            trigger = true;
        }
        if (!trigger) { continue; }
        if (!event.lines.empty())
        {
            pending_ = i;
            line_ = 0;
            return Result<bool>::success(true);
        }
        complete(events, i);
    }
    announced_turn_ = battle.turn();
    for (const auto& unit : events.units)
    {
        if (unit.hp <= 0 && std::find(dead_roles_.begin(), dead_roles_.end(), unit.id) == dead_roles_.end()) { dead_roles_.push_back(unit.id); }
    }
    return Result<bool>::success(true);
}

auto PromotionTransaction::create_dr_equipment(const std::filesystem::path& root) -> Result<PromotionTransaction>
{
    auto source = ResourceBundle(root).try_dr_entry(2, 3);
    if (!source) { return Result<PromotionTransaction>::failure(source.error()); }
    auto items = dr_equipment(source.value());
    if (!items) { return Result<PromotionTransaction>::failure(items.error()); }
    PromotionTransaction result;
    result.item_count_ = s2ne::word(items.value(), 0);
    result.items_ = SharedBytes(std::move(items).value());
    return Result<PromotionTransaction>::success(std::move(result));
}

auto Events::create_dr(const std::filesystem::path& root, unsigned level, unsigned stage_id) -> Result<Events>
{
    auto loaded = DrStage::load(root, stage_id);
    if (!loaded) { return Result<Events>::failure(loaded.error()); }
    const auto& source = loaded.value();
    const ResourceBundle resources(root);
    auto classes = resources.try_dr_entry(2, 4), items = resources.try_dr_entry(2, 3), config = resources.try_dr_entry(1, 16);
    if (!classes) { return Result<Events>::failure(classes.error()); }
    if (!items) { return Result<Events>::failure(items.error()); }
    if (!config) { return Result<Events>::failure(config.error()); }
    ResourceReader c(classes.value()), it(items.value()), cfg(config.value());
    const unsigned count = c.number(16), categories = c.number(22);
    const size_t records = c.number(12, 4), matrix = c.number(18, 4), directory = c.number(24, 4);
    if (!count || !categories || !c.extent(records, size_t(count) * 28) || !c.extent(matrix, size_t(categories) * categories)
        || !c.extent(directory, size_t(count) * 4)) { return Result<Events>::failure(make_error("Invalid DOS class directory")); }
    std::vector<uint8_t> kinds(34 + size_t(count) * 37);
    put_dr_number(kinds, 18, 34, 4);
    put_dr_number(kinds, 22, count, 2);
    put_dr_number(kinds, 24, unsigned(kinds.size()), 4);
    put_dr_number(kinds, 28, categories, 2);
    kinds.insert(kinds.end(), classes.value().begin() + matrix, classes.value().begin() + matrix + size_t(categories) * categories);
    put_dr_number(kinds, 30, unsigned(kinds.size()), 4);
    kinds.insert(kinds.end(), classes.value().begin() + directory, classes.value().begin() + directory + size_t(count) * 4);
    unsigned action_count = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        const size_t p = records + size_t(i) * 28, q = 34 + size_t(i) * 37;
        std::copy_n(classes.value().begin() + p, 16, kinds.begin() + q);
        kinds[q + 17] = classes.value()[p + 16];
        kinds[q + 18] = classes.value()[p + 17];
        std::copy_n(classes.value().begin() + p + 19, 3, kinds.begin() + q + 19);
        kinds[q + 26] = classes.value()[p + 24];
        kinds[q + 33] = classes.value()[p + 27];
        action_count = std::max(action_count, c.number(directory + size_t(i) * 4) + c.number(directory + size_t(i) * 4 + 2));
    }
    const size_t action_data = directory + size_t(count) * 4;
    if (!c.extent(action_data, size_t(action_count) * 19)) { return Result<Events>::failure(c.error()); }
    for (unsigned i = 0; i < action_count; ++i)
    {
        const size_t p = action_data + size_t(i) * 19;
        const size_t q = kinds.size();
        kinds.resize(q + 23);
        std::copy_n(classes.value().begin() + p, 19, kinds.begin() + q);
        kinds[q + 22] = 1;
    }
    const unsigned item_count = it.number(0);
    if (!it.extent(2, size_t(item_count) * 31)) { return Result<Events>::failure(it.error()); }
    auto equipment = dr_equipment(items.value());
    if (!equipment) { return Result<Events>::failure(equipment.error()); }
    size_t configuration = 2 + size_t(cfg.number(0)) * 3;
    configuration += 2 + cfg.number(configuration);
    configuration += 2;
    if (!cfg.extent(configuration, 90)) { return Result<Events>::failure(cfg.error()); }
    Events result;
    result.dos_rules = true;
    result.root_ = root;
    result.stage = result.first_stage = stage_id;
    result.map_id = source.map_id;
    result.stage_music = source.music;
    result.difficulty = std::clamp(level, 1u, 5u);
    std::vector<uint8_t> normalized_config(0x110);
    std::copy_n(config.value().begin() + configuration, 4, normalized_config.begin());
    std::copy_n(config.value().begin() + configuration + 0x30, 42, normalized_config.begin() + 0xD6);
    for (unsigned i = 0; i < result.battle_config.size(); ++i) { result.battle_config[i] = int(int8_t(config.value()[configuration + 0x42 + i])); }
    result.bin_ = SharedBytes(std::move(normalized_config));
    result.kinds_ = SharedBytes(std::move(kinds));
    result.items_ = SharedBytes(std::move(equipment).value());
    result.json_stage_loaded_ = true;
    size_t text = 14;
    for (unsigned section = 0; section < 4; ++section)
    {
        if (section == 3) { text += 2 * (s2ne::word(source.data, 8) + s2ne::word(source.data, 10)); }
        const unsigned length = s2ne::word(source.data, section * 2);
        if (text > source.data.size() || length > source.data.size() - text) { return Result<Events>::failure(make_error("Invalid DOS stage text")); }
        std::vector<uint8_t> value;
        for (unsigned i = 0; i < length && source.data[text + i]; ++i) { value.push_back(source.data[text + i]); }
        if (section == 0) { result.stage_name = value; }
        if (section == 1) { result.briefing = value; }
        if (section == 2) { result.victory_objective = value; }
        if (section == 3) { result.defeat_objective = value; }
        text += length;
    }
    for (const auto& raw : source.units)
    {
        Unit unit{};
        auto stat = [&](size_t offset)
        {
            return int(int16_t(s2ne::word(raw, offset)));
        };
        const unsigned packed = s2ne::word(raw, 16);
        if (!packed || (packed - 1) / 10 >= count) { return Result<Events>::failure(make_error("Invalid DOS unit class")); }
        unit.id = s2ne::word(raw, 0);
        unit.appearance = (packed - 1) / 10 + 1;
        unit.level = int((packed - 1) % 10 + 1);
        unit.x = stat(21);
        unit.y = stat(23);
        unit.hp = unit.max_hp = stat(25);
        unit.mp = unit.max_mp = stat(27);
        unit.st = unit.max_st = stat(29);
        unit.sp = unit.max_sp = stat(31);
        unit.strikeback = stat(33);
        unit.attack = unit.attack_limit = stat(35);
        unit.defense = unit.defense_limit = stat(37);
        unit.fencing = stat(39);
        unit.tactics = unit.base_tactics = stat(41);
        unit.behavior = int(int8_t(raw[43]));
        unit.direction = raw[44] & 3;
        unit.animation_action = raw[44] >> 2;
        unit.first_turn = int(int8_t(raw[45]));
        unit.last_turn = int(int8_t(raw[46]));
        unit.allegiance_tag = raw[15] & 15;
        unit.ai_role10 = int(int8_t(raw[18]));
        unit.persistent_role6 = int(int8_t(raw[19]));
        unit.retreat_role14 = int(int8_t(raw[20]));
        unit.runtime_role_selector = unit.behavior == 3 ? 1 : 0;
        if (unit.behavior == 4) { unit.status_flags |= 0x40; }
        unit.physical_kill_xp = s2ne::word(raw, 50);
        for (unsigned i = 0; i < 11; ++i) { unit.learned[i] = s2ne::word(raw, 72 + size_t(i) * 2); }
        for (unsigned i = 2; i < 15 && raw[i]; ++i) { unit.name.push_back(raw[i]); }
        const size_t kind = 34 + size_t(unit.appearance - 1) * 37;
        unit.experience_threshold = s2ne::word(result.kinds_, kind + 14);
        unit.movement_type = int(int8_t(result.kinds_[kind + 18]));
        unit.kind_attribute = result.kinds_[kind + 26];
        unit.base_action_points = int(int8_t(result.kinds_[kind + 21]));
        unit.portrait = unit.id < 200 ? unit.id : result.kinds_[kind + 13];
        if (result.kinds_[kind + 19]) { unit.abilities = uint32_t(1) << ((result.kinds_[kind + 19] - 1) & 31); }
        for (size_t i = kind; i < kind + 13 && result.kinds_[i]; ++i) { unit.profession.push_back(result.kinds_[i]); }
        for (unsigned i = 0; i < 6; ++i)
        {
            const unsigned item = s2ne::word(raw, 60 + size_t(i) * 2);
            if (!item) { continue; }
            if (item > item_count) { return Result<Events>::failure(make_error("Invalid DOS unit item")); }
            int type = result.items_[2 + size_t(item - 1) * 38 + 14];
            if (type >= 1 && type <= 6) { unit.equipment[0] = item; }
            else if (type >= 7 && type <= 11) { unit.equipment[size_t(type - 6)] = item; }
            else if (type != 12) { return Result<Events>::failure(make_error("Invalid DOS equipment type")); }
        }
        for (unsigned item : unit.equipment)
        {
            if (!item) { continue; }
            size_t p = 2 + size_t(item - 1) * 38;
            int attack = int(int16_t(s2ne::word(result.items_, p + 17))), defense = int(int8_t(result.items_[p + 21])), ap = int(int8_t(result.items_[p + 24]));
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
        if (unit.npc_class())
        {
            int factor = result.kinds_[kind + 20];
            unsigned proficiency = unsigned(std::clamp(int(config.value()[configuration + 0x3A]) * int(result.difficulty) * factor / 10 + unit.level * factor / 20, 0, 999));
            if (unit.equipment[0])
            {
                unsigned type = result.items_[2 + size_t(unit.equipment[0] - 1) * 38 + 14];
                unit.weapon_proficiency.at(type - 1) = proficiency;
            }
        }
        result.units.push_back(std::move(unit));
    }
    return Result<Events>::success(std::move(result));
}

auto Battle::try_load_dr(const std::filesystem::path& root, const std::filesystem::path& interface_root, const Events& events) -> Result<Battle>
{
    auto stage = DrStage::load(root, events.stage);
    if (!stage) { return Result<Battle>::failure(stage.error()); }
    auto loaded = try_load(interface_root, 1);
    if (!loaded) { return Result<Battle>::failure(loaded.error()); }
    Battle result = std::move(loaded).value();
    result.width_ = stage.value().width;
    result.height_ = stage.value().height;
    result.cells_.clear();
    const auto& map = stage.value().map_record;
    for (size_t i = 0; i < size_t(result.width_) * result.height_; ++i)
    {
        const size_t p = 16 + i * 5;
        result.cells_.push_back({ map.at(p), int(word(map, p + 1)), int(word(map, p + 3)) });
    }
    result.sealed_cells_.clear();
    result.teleport_pads_.clear();
    size_t special = 16 + size_t(result.width_) * result.height_ * 5 + size_t(stage.value().scenery_count) * 10;
    for (unsigned i = 0; i < stage.value().special_count; ++i)
    {
        size_t p = special + size_t(i) * 6;
        if (word(map, p + 4) & 0x8000) { result.sealed_cells_.push_back({ int(int16_t(word(map, p))), int(int16_t(word(map, p + 2))) }); }
    }
    const ResourceBundle resources(root);
    auto attributes = resources.try_dr_entry(2, 8), movement = resources.try_dr_entry(2, 5), sequences = resources.try_dr_entry(2, 24);
    auto config = resources.try_dr_entry(1, 16), kinds = resources.try_dr_entry(2, 4);
    if (!attributes) { return Result<Battle>::failure(attributes.error()); }
    if (!movement) { return Result<Battle>::failure(movement.error()); }
    if (!sequences) { return Result<Battle>::failure(sequences.error()); }
    if (!config) { return Result<Battle>::failure(config.error()); }
    if (!kinds) { return Result<Battle>::failure(kinds.error()); }
    ResourceReader a(attributes.value());
    unsigned grounds = a.number(0), objects = a.number(2);
    if (!a.extent(6, size_t(grounds + objects) * 2)) { return Result<Battle>::failure(a.error()); }
    result.ground_attributes_.clear();
    result.object_attributes_.clear();
    for (unsigned i = 0; i < grounds; ++i) { result.ground_attributes_.push_back(a.number(6 + size_t(i) * 2)); }
    for (unsigned i = 0; i < objects; ++i) { result.object_attributes_.push_back(a.number(6 + size_t(grounds + i) * 2)); }
    result.movement_ = std::move(movement).value();
    ResourceReader s(sequences.value());
    unsigned appearances = s.number(0);
    if (!s.extent(2, size_t(appearances) * 208)) { return Result<Battle>::failure(s.error()); }
    result.action_sequences_.clear();
    result.action_sequences_.resize(appearances);
    for (unsigned i = 0; i < appearances; ++i)
    {
        size_t p = 2 + size_t(appearances) * 8 + size_t(i) * 200, end = p + 200;
        for (auto& sequence : result.action_sequences_[i])
        {
            while (p < end && sequences.value()[p]) { sequence.push_back(sequences.value()[p++]); }
            if (p == end) { break; }
            ++p;
        }
    }
    ResourceReader cfg(config.value()), k(kinds.value());
    size_t p = 2 + size_t(cfg.number(0)) * 3;
    p += 2 + cfg.number(p);
    p += 2;
    if (!cfg.extent(p, 90)) { return Result<Battle>::failure(cfg.error()); }
    for (unsigned i = 0; i < 4; ++i) { result.ai_config_[i] = int(int8_t(config.value()[p + i])); }
    for (unsigned i = 0x30; i < 90; ++i) { result.ai_config_[i + 0xA6] = int(int8_t(config.value()[p + i])); }
    result.config_ = events.battle_config;
    result.ai_kind_classes_.clear();
    result.kind_movement_types_.clear();
    unsigned count = k.number(16);
    size_t records = k.number(12, 4);
    if (!k.extent(records, size_t(count) * 28)) { return Result<Battle>::failure(k.error()); }
    for (unsigned i = 0; i < count; ++i)
    {
        result.ai_kind_classes_.push_back(int(int8_t(kinds.value()[records + size_t(i) * 28 + 16])));
        result.kind_movement_types_.push_back(int(int8_t(kinds.value()[records + size_t(i) * 28 + 17])));
    }
    result.hostile_resources_ = std::make_shared<Events>(events);
    auto equipment = PromotionTransaction::create_dr_equipment(root);
    if (!equipment) { return Result<Battle>::failure(equipment.error()); }
    result.physical_equipment_ = std::make_shared<PromotionTransaction>(std::move(equipment).value());
    return Result<Battle>::success(std::move(result));
}

auto Map::create_dr(const std::filesystem::path& root, const std::filesystem::path& interface_root) -> Result<Map>
{
    const ResourceBundle resources(root);
    auto palette = read_resource(root / "SUPER2.PAL");
    if (!palette) { return Result<Map>::failure(palette.error()); }
    Map result;
    result.root_ = root;
    result.effect_resource_root_ = interface_root.empty() ? root : interface_root;
    auto pal = std::move(palette).value();
    pal.resize(std::max(size_t(1384), pal.size()));
    std::fill_n(pal.begin(), 3, uint8_t(0));
    std::vector<uint8_t> archive;
    auto put = [](std::vector<uint8_t>& bytes, size_t offset, unsigned value, unsigned size)
    {
        for (unsigned i = 0; i < size; ++i) { bytes.at(offset + i) = uint8_t(value >> (i * 8)); }
    };
    constexpr std::array<unsigned, 7> entries{ 24, 25, 29, 28, 27, 7, 8 };
    for (unsigned group = 1; group <= 8; ++group)
    {
        std::vector<uint8_t> data(2);
        if (group <= entries.size())
        {
            auto loaded = resources.try_dr_entry(2, entries[group - 1]);
            if (!loaded) { return Result<Map>::failure(loaded.error()); }
            data = std::move(loaded).value();
        }
        if (group == 6)
        {
            ResourceReader source(data);
            unsigned count = source.number(0);
            if (!source.extent(2, size_t(count) * 8)) { return Result<Map>::failure(source.error()); }
            std::vector<uint8_t> expanded(2 + size_t(count) * 8);
            put(expanded, 0, count, 2);
            for (unsigned i = 0; i < count; ++i)
            {
                size_t offset = source.number(2 + size_t(i) * 8, 4), length = source.number(6 + size_t(i) * 8, 4);
                if (length < 16 || !source.extent(offset, length)) { return Result<Map>::failure(make_error("Invalid DOS map extent")); }
                put(expanded, 2 + size_t(i) * 8, unsigned(expanded.size()), 4);
                put(expanded, 6 + size_t(i) * 8, unsigned(length + 12), 4);
                expanded.insert(expanded.end(), data.begin() + offset, data.begin() + offset + 16);
                expanded.insert(expanded.end(), 12, uint8_t(0));
                expanded.insert(expanded.end(), data.begin() + offset + 16, data.begin() + offset + length);
            }
            data = std::move(expanded);
        }
        put(pal, 1320 + size_t(group - 1) * 8, unsigned(archive.size()) + 9 + group, 4);
        put(pal, 1324 + size_t(group - 1) * 8, unsigned(data.size()) + 9 + group, 4);
        archive.insert(archive.end(), data.begin(), data.end());
    }
    result.prg_ = SharedBytes(std::move(archive));
    result.pal_ = SharedBytes(std::move(pal));
    result.palette_ = std::make_shared<const Palette>(result.pal_);
    for (unsigned color = 0; color < 256; ++color)
    {
        result.object_shadows_[0][color] = result.palette_->map(6, color);
        result.object_shadows_[1][color] = result.palette_->map(4, color);
    }
    ResourceReader attributes(result.prg_);
    const size_t base = result.group(7);
    const unsigned grounds = attributes.number(base), objects = attributes.number(base + 2), scenery = attributes.number(base + 4);
    const size_t start = base + 6 + size_t(grounds) * 2;
    if (!attributes.extent(start, size_t(objects + scenery) * 2)) { return Result<Map>::failure(attributes.error()); }
    for (unsigned i = 0; i < objects; ++i) { result.object_attributes_.push_back(attributes.number(start + size_t(i) * 2)); }
    for (unsigned i = 0; i < scenery; ++i) { result.scenery_attributes_.push_back(attributes.number(start + size_t(objects + i) * 2)); }
    auto movement = resources.try_dr_entry(2, 5);
    if (!movement) { return Result<Map>::failure(movement.error()); }
    ResourceReader terrain(movement.value());
    const unsigned stride = terrain.number(0);
    result.terrain_ground_names_ = terrain.number(2);
    result.terrain_object_names_ = terrain.number(4);
    const size_t names = 6 + size_t(stride) * word(result.prg_, result.group(1)) * 3;
    if (!terrain.extent(names, size_t(stride) * 11)) { return Result<Map>::failure(terrain.error()); }
    result.terrain_names_.assign(movement.value().begin() + names, movement.value().begin() + names + size_t(stride) * 11);
    return Result<Map>::success(std::move(result));
}

auto DrStage::load(const std::filesystem::path& root, unsigned id) -> Result<DrStage>
{
    const ResourceBundle resources(root);
    auto stage_result = resources.try_dr_entry(1, 1);
    if (!stage_result) { return Result<DrStage>::failure(stage_result.error()); }
    const auto& stages = stage_result.value();
    ResourceReader r(stages);
    const unsigned count = r.number(0);
    if (!r || !id || id > count || !r.extent(2, size_t(count) * 27))
    {
        return Result<DrStage>::failure(make_error("Invalid DOS stage directory/ID"));
    }
    const size_t header = 2 + size_t(id - 1) * 27;
    const size_t offset = r.number(header, 4), length = r.number(header + 4, 4);
    const unsigned unit_count = r.number(header + 8, 1);
    const size_t units = r.number(header + 23, 4);
    if (!r.extent(offset, length) || length < 14 || units < 14 || units > length || size_t(unit_count) * 94 > length - units)
    {
        return Result<DrStage>::failure(make_error("Invalid DOS stage data/unit extent"));
    }
    DrStage result;
    result.id = id;
    result.map_id = r.number(header + 9, 1);
    result.music = r.number(header + 10, 1);
    std::copy_n(stages.begin() + header, result.header.size(), result.header.begin());
    result.data.assign(stages.begin() + offset, stages.begin() + offset + length);
    for (unsigned i = 0; i < unit_count; ++i)
    {
        std::array<uint8_t, 94> unit;
        std::copy_n(stages.begin() + offset + units + size_t(i) * unit.size(), unit.size(), unit.begin());
        result.units.push_back(unit);
    }
    const size_t event_start = units + size_t(unit_count) * 94;
    ResourceReader script(result.data);
    if (!script.extent(event_start, 4)) { return Result<DrStage>::failure(script.error()); }
    const unsigned event_count = script.number(event_start), event_size = script.number(event_start + 2);
    if (event_size < size_t(event_count) * 18 || !script.extent(event_start + 4, event_size))
    {
        return Result<DrStage>::failure(make_error("Invalid DOS event directory extent"));
    }
    const size_t event_end = event_start + 4 + event_size;
    for (unsigned i = 0; i < event_count; ++i)
    {
        const size_t p = event_start + 4 + size_t(i) * 18;
        ScriptEvent event;
        event.type = script.number(p, 1);
        event.completion_flag = script.number(p + 1, 1);
        for (unsigned j = 0; j < event.operands.size(); ++j) { event.operands[j] = int(int16_t(script.number(p + 2 + j * 2))); }
        const size_t payload = script.number(p + 10, 4), length = script.number(p + 14), lines = script.number(p + 16);
        if (payload < 4 + size_t(event_count) * 18 || payload > event_end - event_start || length > event_end - event_start - payload
            || lines * 23 > length)
        {
            return Result<DrStage>::failure(make_error("Invalid DOS event payload extent"));
        }
        const size_t start = event_start + payload;
        for (unsigned j = 0; j < lines; ++j)
        {
            const size_t q = start + size_t(j) * 23;
            DialogueLine line;
            line.speaker = int(int16_t(script.number(q)));
            line.music_before = int(int16_t(script.number(q + 2)));
            line.music_after = int(int16_t(script.number(q + 4)));
            for (size_t k = q + 6; k < q + 19 && result.data[k]; ++k) { line.name.push_back(result.data[k]); }
            const size_t text = lines * 23 + script.number(q + 19), text_length = script.number(q + 21);
            if (!text_length || text > length || text_length > length - text || result.data[start + text + text_length - 1] != 0)
            {
                return Result<DrStage>::failure(make_error("Invalid DOS dialogue text extent"));
            }
            line.text.assign(result.data.begin() + start + text, result.data.begin() + start + text + text_length - 1);
            event.lines.push_back(std::move(line));
        }
        result.events.push_back(std::move(event));
    }
    auto maps_result = resources.try_dr_entry(2, 7);
    if (!maps_result) { return Result<DrStage>::failure(maps_result.error()); }
    const auto& maps = maps_result.value();
    ResourceReader m(maps);
    const unsigned map_count = m.number(0);
    if (!m || !result.map_id || result.map_id > map_count || !m.extent(2, size_t(map_count) * 8))
    {
        return Result<DrStage>::failure(make_error("Invalid DOS map directory/ID"));
    }
    const size_t entry = 2 + size_t(result.map_id - 1) * 8;
    const size_t map = m.number(entry, 4), map_length = m.number(entry + 4, 4);
    if (map_length < 16 || !m.extent(map, map_length))
    {
        return Result<DrStage>::failure(make_error("Invalid DOS map record extent"));
    }
    result.width = m.number(map);
    const unsigned rows = m.number(map + 2);
    result.height = rows * 2;
    if (!result.width || result.width > 256 || !rows || rows > 256 || m.number(map + 4) != result.width * rows * 2)
    {
        return Result<DrStage>::failure(make_error("Invalid DOS staggered map geometry"));
    }
    result.scenery_count = m.number(map + 12);
    result.special_count = m.number(map + 14);
    const size_t lookup = 16 + size_t(result.width) * result.height * 5 + size_t(result.scenery_count) * 10 + size_t(result.special_count) * 6;
    if (lookup > map_length)
    {
        return Result<DrStage>::failure(make_error("Truncated DOS map cells/scenery"));
    }
    result.map_record.assign(maps.begin() + map, maps.begin() + map + map_length);
    return Result<DrStage>::success(std::move(result));
}
}    //namespace s2ne
