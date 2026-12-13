#include "campaign.h"
#include "battle.h"
#include "battle_direction.h"
#include "path_encoding.h"

namespace s2ne
{
auto Campaign::contact_predicate(const Events& events, const Battle& battle, size_t event) -> std::optional<bool>
{
    if (events.type(event) != 17 || events.condition(event) != 0) { return std::nullopt; }
    const auto find = [&](int id) -> const Events::Unit*
    {
        for (bool hostile : { false, true })
        {
            for (const auto& unit : events.units)
            {
                if (int(unit.id) == id && unit.hostile() == hostile && (unit.status_flags & 0x80) && !(unit.status_flags & 0x20)) { return &unit; }
            }
        }
        return nullptr;
    };
    const auto* first = find(events.event_word(event, 5));
    const auto* second = find(events.event_word(event, 7));
    if (!first || !second) { return false; }
    const Battle::Point a{ first->x, first->y }, b{ second->x, second->y };
    if (!battle.valid(a) || !battle.valid(b) || !Battle::adjacent(a, b)) { return false; }
    return std::abs(battle.cell(a).elevation - battle.cell(b).elevation) <= 3;
}

auto Campaign::table() const -> size_t { return dword(pal_, 848) - 11; }

auto Campaign::try_header(unsigned stage) const -> s2ne::Result<size_t>
{
    if (!stage || stage > word(bin_, table()))
    {
        return s2ne::Result<size_t>::failure(make_error("Invalid campaign stage"));
    }
    return s2ne::Result<size_t>::success(table() + 2 + (stage - 1) * 30);
}

auto Campaign::header(unsigned stage) const -> size_t
{
    auto result = try_header(stage);
    return std::move(result).value();
}

auto Campaign::pixel(std::vector<uint8_t>& image, int x, int y, unsigned color) const -> void
{
    if (x < 0 || y < 0 || x >= 640 || y >= 480)
    {
        return;
    }
    size_t p = (size_t(y) * 640 + x) * 4;
    for (unsigned k = 0; k < 3; ++k)
    {
        image.at(p + k) = uint8_t(unsigned(pal_.at(color * 3 + k)) * 255 / 63);
    }
    image.at(p + 3) = 255;
}

auto Campaign::create(const std::filesystem::path& root) -> Result<Campaign>
{
    Campaign result;
    result.root_ = root;
    std::ifstream manifest(root / "content.json");
    if (manifest)
    {
        const auto content = nlohmann::json::parse(manifest, nullptr, false);
        result.s1_directions_ = content.is_object() && content.contains("name") && content["name"] == "S1";
    }
    auto font = Menu::create(root);
    if (!font)
    {
        return Result<Campaign>::failure(font.error());
    }
    result.font_ = std::move(font).value();
    for (auto pair : { std::pair{ &result.bin_, "SUPERSP.BIN" }, std::pair{ &result.pal_, "SUPERSP.PAL" }, std::pair{ &result.cel_, "SUPERSP.CEL" }, std::pair{ &result.prg_, "SUPERSP.PRG" } })
    {
        auto bytes = read_shared_resource(root / pair.second);
        if (!bytes)
        {
            return Result<Campaign>::failure(bytes.error());
        }
        *pair.first = std::move(bytes).value();
    }
    auto items = read_resource(root / "ITEMSP.BIN");
    if (!items) { return Result<Campaign>::failure(items.error()); }
    result.items_ = std::move(items).value();
    ResourceReader pal(result.pal_), bin(result.bin_);
    unsigned raw = pal.number(848, 4);
    if (!pal)
    {
        return Result<Campaign>::failure(pal.error());
    }
    if (raw < 11)
    {
        return Result<Campaign>::failure(make_error("Invalid campaign table address"));
    }
    unsigned count = bin.number(raw - 11);
    if (!bin)
    {
        return Result<Campaign>::failure(bin.error());
    }
    for (unsigned id = 1; id <= count; ++id)
    {
        auto stage = result.try_stage(id);
        if (!stage)
        {
            return Result<Campaign>::failure(stage.error());
        }
    }
    return Result<Campaign>::success(std::move(result));
}

Campaign::Campaign(const std::filesystem::path& root)
{
    auto result = create(root);
    if (!result)
    {
        fatal(result.error());
    }
    *this = std::move(result).value();
}

auto Campaign::try_fourth_campaign_entry(const std::filesystem::path& root) -> Result<unsigned>
{
    const auto path = legacy_dr_preview_root(root) / "manifest.json";
    std::ifstream input(path, std::ios::binary);
    if (!input) { return Result<unsigned>::failure(make_error("Cannot open fourth-campaign manifest: " + path_utf8(path))); }
    auto manifest = nlohmann::json::parse(input, nullptr, false);
    if (manifest.is_discarded() || !manifest.is_object() || !manifest.contains("route") || manifest.at("route") != 4
        || !manifest.contains("schema_version") || manifest.at("schema_version") != 1
        || !manifest.contains("runtime_ready") || !manifest.at("runtime_ready").is_boolean())
    {
        return Result<unsigned>::failure(make_error("Invalid fourth-campaign manifest: " + path_utf8(path)));
    }
    if (!manifest.at("runtime_ready").get<bool>())
    {
        return Result<unsigned>::failure(make_error("Fourth campaign is not runtime-ready; finish data conversion and resource registration: " + path_utf8(path)));
    }
    if (!manifest.contains("entry_stage") || !manifest.at("entry_stage").is_number_unsigned()
        || manifest.at("entry_stage").get<uint64_t>() > 502)
    {
        return Result<unsigned>::failure(make_error("Missing fourth-campaign entry stage: " + path_utf8(path)));
    }
    const unsigned entry = manifest.at("entry_stage").get<unsigned>();
    if (entry < 401 || entry > 502) { return Result<unsigned>::failure(make_error("Invalid fourth-campaign entry stage")); }
    return Result<unsigned>::success(entry);
}

auto Campaign::try_imported_stage(const std::filesystem::path& path, unsigned id) -> Result<Stage>
{
    if (!is_fourth_stage(id)) { return Result<Stage>::failure(make_error("Invalid imported campaign stage ID")); }
    std::ifstream input(path, std::ios::binary);
    if (!input) { return Result<Stage>::failure(make_error("Cannot open fourth-campaign stage: " + path_utf8(path))); }
    auto json = nlohmann::json::parse(input, nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("route") || !json.at("route").is_object())
    {
        return Result<Stage>::failure(make_error("Missing fourth-campaign stage route: " + path_utf8(path)));
    }
    const auto& route = json.at("route");
    if (!route.contains("next_stage") || !route.at("next_stage").is_number_unsigned()
        || !route.contains("mode") || !route.at("mode").is_number_unsigned()
        || !json.contains("name"))
    {
        return Result<Stage>::failure(make_error("Incomplete fourth-campaign stage: " + path_utf8(path)));
    }
    Stage stage;
    stage.id = id;
    const auto next = route.at("next_stage").get<uint64_t>();
    const auto mode = route.at("mode").get<uint64_t>();
    if ((next != 0 && (next < 401 || next > 502)) || mode > 3 || !read_json_text(json.at("name"), stage.name))
    {
        return Result<Stage>::failure(make_error("Invalid fourth-campaign route or name: " + path_utf8(path)));
    }
    stage.next = unsigned(next);
    stage.mode = unsigned(mode);
    const auto read_conditions = [](const nlohmann::json& source, std::vector<int>& output) -> bool
    {
        if (!source.is_array()) { return false; }
        for (const auto& value : source)
        {
            if (!value.is_number_integer()) { return false; }
            if (value.is_number_unsigned() && value.get<uint64_t>() > 32767) { return false; }
            const auto number = value.get<int64_t>();
            if (number < -32768 || number > 32767) { return false; }
            output.push_back(int(number));
        }
        return true;
    };
    if (!json.contains("victory_conditions") || !json.at("victory_conditions").is_array() || json.at("victory_conditions").size() != 2
        || !read_conditions(json.at("victory_conditions")[0], stage.victory[0])
        || !read_conditions(json.at("victory_conditions")[1], stage.victory[1])
        || !json.contains("defeat_conditions") || !read_conditions(json.at("defeat_conditions"), stage.defeat)
        || !json.contains("rewards") || !json.at("rewards").is_array())
    {
        return Result<Stage>::failure(make_error("Invalid fourth-campaign conditions or rewards: " + path_utf8(path)));
    }
    for (const auto& source : json.at("rewards"))
    {
        if (!source.is_object() || !source.contains("type") || !source.at("type").is_number_unsigned()
            || source.at("type").get<uint64_t>() < 1 || source.at("type").get<uint64_t>() > 4 || !source.contains("values"))
        {
            return Result<Stage>::failure(make_error("Invalid fourth-campaign reward: " + path_utf8(path)));
        }
        Reward reward;
        reward.type = source.at("type").get<unsigned>();
        if (!read_conditions(source.at("values"), reward.values)) { return Result<Stage>::failure(make_error("Invalid fourth-campaign reward values")); }
        stage.rewards.push_back(std::move(reward));
    }
    return Result<Stage>::success(std::move(stage));
}

auto Campaign::try_stage(unsigned id) const -> Result<Stage>
{
    if (is_fourth_stage(id)) { return try_imported_stage(legacy_dr_preview_root(root_) / ("stage-" + std::to_string(id - 400) + ".json"), id); }
    if (id > 400) { return Result<Stage>::failure(make_error("Invalid campaign stage ID")); }
    if (id >= 201)
    {
        const auto json_path = stage_content_file(root_, "stage-" + std::to_string(id) + ".json");
        if (!std::filesystem::exists(json_path))
        {
            return Result<Stage>::failure(make_error("Missing third-route stage JSON: " + path_utf8(json_path)));
        }
        std::ifstream input(json_path, std::ios::binary);
        if (!input)
        {
            return Result<Stage>::failure(make_error("Cannot open third-route stage JSON: " + path_utf8(json_path)));
        }
        std::string text(std::istreambuf_iterator<char>(input), {});
        auto json = nlohmann::json::parse(text, nullptr, false);
        if (json.is_discarded() || !json.is_object() || !json.contains("route") || !json.at("route").is_object())
        {
            return Result<Stage>::failure(make_error("Invalid third-route stage JSON: " + path_utf8(json_path)));
        }
        const auto& route = json.at("route");
        if (!route.contains("next_stage") || !route.at("next_stage").is_number_unsigned() || !route.contains("mode")
            || !route.at("mode").is_number_unsigned())
        {
            return Result<Stage>::failure(make_error("Incomplete third-route stage route: " + path_utf8(json_path)));
        }
        auto original = try_stage(original_stage_id(id));
        if (!original) { return original; }
        Stage stage = std::move(original).value();
        stage.id = id;
        stage.next = route.at("next_stage").get<unsigned>();
        stage.mode = route.at("mode").get<unsigned>();
        if (json.contains("victory_conditions"))
        {
            const auto& conditions = json.at("victory_conditions");
            if (!conditions.is_array() || conditions.size() != 1 || !conditions[0].is_number_integer() || conditions[0].get<int>() != 0)
            {
                return Result<Stage>::failure(make_error("Invalid third-route victory conditions: " + path_utf8(json_path)));
            }
            stage.victory[0] = { 0 };
            stage.victory[1].clear();
        }
        if (json.contains("defeat_conditions"))
        {
            const auto& conditions = json.at("defeat_conditions");
            if (!conditions.is_array() || conditions.empty()) { return Result<Stage>::failure(make_error("Invalid third-route defeat conditions: " + path_utf8(json_path))); }
            stage.defeat.clear();
            for (const auto& condition : conditions)
            {
                if (!condition.is_number_integer() || condition.get<int>() < 1 || condition.get<int>() > 43) { return Result<Stage>::failure(make_error("Invalid third-route defeat role: " + path_utf8(json_path))); }
                stage.defeat.push_back(condition.get<int>());
            }
        }
        return Result<Stage>::success(std::move(stage));
    }
    const unsigned source_id = original_stage_id(id);
    ResourceReader pal(pal_), bin(bin_);
    unsigned raw = pal.number(848, 4);
    if (!pal)
    {
        return Result<Stage>::failure(pal.error());
    }
    if (raw < 11)
    {
        return Result<Stage>::failure(make_error("Invalid campaign stage table"));
    }
    size_t table = raw - 11;
    unsigned count = bin.number(table);
    if (!source_id || source_id > count)
    {
        return Result<Stage>::failure(make_error("Invalid campaign stage"));
    }
    size_t h = table + 2 + size_t(source_id - 1) * 30;
    if (!bin.extent(h, 30))
    {
        return Result<Stage>::failure(bin.error());
    }
    size_t data = table + bin.number(h, 4), length = bin.number(h + 4, 4);
    if (!bin.extent(data, length))
    {
        return Result<Stage>::failure(bin.error());
    }
    size_t end = data + length;
    Stage stage;
    stage.id = id;
    stage.next = bin.number(h + 12, 1);
    stage.side = bin.number(h + 16, 1);
    stage.mode = bin.number(h + 21, 1);
    const auto json_path = stage_content_file(root_, "stage-" + std::to_string(id) + ".json");
    if (!std::filesystem::is_regular_file(root_ / "content.json") && std::filesystem::exists(json_path))
    {
        std::ifstream input(json_path, std::ios::binary);
        if (!input)
        {
            return Result<Stage>::failure(make_error("Cannot open stage JSON route: " + path_utf8(json_path)));
        }
        std::string text(std::istreambuf_iterator<char>(input), {});
        auto json = nlohmann::json::parse(text, nullptr, false);
        if (json.is_discarded() || !json.is_object() || !json.contains("route") || !json.at("route").is_object())
        {
            return Result<Stage>::failure(make_error("Invalid stage JSON route: " + path_utf8(json_path)));
        }
        const auto& route = json.at("route");
        stage.next = route.value("next_stage", stage.next);
        stage.mode = route.value("mode", stage.mode);
    }
    unsigned sections = bin.number(h + 25, 1);
    size_t values = data + sections * 4;
    if (values > end)
    {
        return Result<Stage>::failure(make_error("Truncated campaign directory"));
    }
    for (unsigned i = 0; i < sections; ++i)
    {
        unsigned type = bin.number(data + i * 4), n = bin.number(data + i * 4 + 2);
        if (size_t(n) * 2 > end - values)
        {
            return Result<Stage>::failure(make_error("Truncated campaign reward"));
        }
        if (type >= 1 && type <= 4)
        {
            Reward reward;
            reward.type = type;
            for (unsigned j = 0; j < n; ++j)
            {
                reward.values.push_back(int(int16_t(bin.number(values + j * 2))));
            }
            stage.rewards.push_back(std::move(reward));
        }
        values += size_t(n) * 2;
    }
    size_t section = data + bin.number(h + 26, 4) + bin.number(h + 8, 1) * 101;
    if (section > end || end - section < 14)
    {
        return Result<Stage>::failure(make_error("Invalid campaign objectives"));
    }
    size_t total = 0;
    for (unsigned i : { 0u, 2u, 4u, 6u })
    {
        total += bin.number(section + i);
    }
    for (unsigned i : { 8u, 10u, 12u })
    {
        total += size_t(bin.number(section + i)) * 2;
    }
    if (total > end - section - 14)
    {
        return Result<Stage>::failure(make_error("Campaign conditions outside stage"));
    }
    size_t p = section + 14;
    for (unsigned i = 0; i < bin.number(section); ++i)
    {
        uint8_t c = bin_[p + i];
        if (c)
        {
            stage.name.push_back(c);
        }
    }
    p += bin.number(section) + bin.number(section + 2) + bin.number(section + 4);
    for (unsigned k = 0; k < 2; ++k)
    {
        for (unsigned j = 0; j < bin.number(section + 8 + k * 2); ++j)
        {
            stage.victory[k].push_back(int(int16_t(bin.number(p))));
            p += 2;
        }
    }
    p += bin.number(section + 6);
    for (unsigned j = 0; j < bin.number(section + 12); ++j)
    {
        stage.defeat.push_back(int(int16_t(bin.number(p))));
        p += 2;
    }
    if (!bin)
    {
        return Result<Stage>::failure(bin.error());
    }
    return Result<Stage>::success(std::move(stage));
}

auto Campaign::stage(unsigned id) const -> Stage
{
    auto result = try_stage(id);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto Campaign::try_story_animation_group(const Events& events, size_t begin) -> s2ne::Result<StoryAnimationGroup>
{
    if (begin >= events.event_count())
    {
        return s2ne::Result<StoryAnimationGroup>::failure(make_error("Invalid grouped animation event index"));
    }
    unsigned condition = events.condition(begin);
    if (events.type(begin) != 15 || (condition != 0 && condition != 3))
    {
        return s2ne::Result<StoryAnimationGroup>::failure(make_error("Not an original grouped animation event"));
    }
    int capacity = events.event_word(begin, 5), flag = events.event_word(begin, 3);
    if (capacity <= 0 || flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
    {
        return s2ne::Result<StoryAnimationGroup>::failure(make_error("Original grouped animation trigger unavailable"));
    }
    StoryAnimationGroup group;
    group.hostile = condition == 3;
    group.begin = begin;
    group.end = events.event_count();
    for (size_t i = begin + 1; i < events.event_count(); ++i)
    {
        if (events.type(i) != 15 || events.event_word(i, 3) != flag)
        {
            continue;
        }
        if (events.condition(i) == condition + 2)
        {
            group.end = i;
            break;
        }
        if (events.condition(i) != condition + 1)
        {
            continue;
        }
        if (group.roles.size() >= size_t(capacity))
        {
            return s2ne::Result<StoryAnimationGroup>::failure(make_error("Original grouped animation capacity exceeded"));
        }
        int id = events.event_word(i, 5);
        if (id > 0)
        {
            group.roles.push_back({ unsigned(id), events.event_word(i, 7), events.event_word(i, 9) * 4, i });
        }
    }
    if (group.end == events.event_count())
    {
        return s2ne::Result<StoryAnimationGroup>::failure(make_error("Original grouped animation terminator missing"));
    }
    return s2ne::Result<StoryAnimationGroup>::success(group);
}

auto Campaign::story_animation_group(const Events& events, size_t begin) -> StoryAnimationGroup
{
    auto result = try_story_animation_group(events, begin);
    return std::move(result).value();
}

auto Campaign::try_story_movement_group(const Events& events, size_t event) -> s2ne::Result<StoryMovementGroup>
{
    if (event >= events.event_count())
    {
        return s2ne::Result<StoryMovementGroup>::failure(make_error("Invalid grouped movement event index"));
    }
    int condition = events.condition(event), flag = events.event_word(event, 3), capacity = events.event_word(event, 5);
    if (events.type(event) != 16 || (condition != 0 && condition != 4) || capacity <= 0)
    {
        return s2ne::Result<StoryMovementGroup>::failure(make_error("Invalid original grouped movement header"));
    }
    StoryMovementGroup group{ event, events.event_count(), condition == 4, unsigned(events.event_word(event, 7)), {} };
    for (size_t i = event + 1; i < events.event_count(); ++i)
    {
        if (events.type(i) != 16 || events.event_word(i, 3) != flag)
        {
            continue;
        }
        if (events.condition(i) == condition + 3)
        {
            group.end = i;
            break;
        }
        if (events.condition(i) == condition + 2)
        {
            return s2ne::Result<StoryMovementGroup>::failure(make_error("Original grouped movement role-relative operand requires461808"));
        }
        if (events.condition(i) != condition + 1)
        {
            continue;
        }
        int id = events.event_word(i, 5);
        if (id <= 0)
        {
            continue;
        }
        if (group.roles.size() >= size_t(capacity))
        {
            return s2ne::Result<StoryMovementGroup>::failure(make_error("Original grouped movement capacity exceeded"));
        }
        group.roles.push_back({ unsigned(id), events.event_word(i, 7), events.event_word(i, 9), i });
    }
    // 422074 also ends the scan at event_count; a same-flag terminator is optional.
    return s2ne::Result<StoryMovementGroup>::success(group);
}

auto Campaign::story_movement_group(const Events& events, size_t event) -> StoryMovementGroup
{
    auto result = try_story_movement_group(events, event);
    return std::move(result).value();
}

auto Campaign::try_completed_story_route(const Events& source, const Events& completed, unsigned header_next) -> s2ne::Result<unsigned>
{
    if (source.stage != completed.stage || source.event_count() != completed.event_count())
    {
        return s2ne::Result<unsigned>::failure(make_error("Mismatched original story event state"));
    }
    unsigned target = 0;
    for (size_t i = 0; i < source.event_count(); ++i)
    {
        if (source.type(i) != 9 || source.condition(i) != 6 || completed.type(i) != 0)
        {
            continue;
        }
        int flag = source.event_word(i, 3), route = source.event_word(i, 5);
        if (flag >= 1 && flag <= 80 && completed.flags[size_t(flag - 1)] && route > 0)
        {
            // 41C397/41C3A0 scan records in order; each successful 420DC3
            // assignment replaces 4F7CE0, including later flag-chain overrides.
            target = unsigned(route);
        }
    }
    if (!target && header_next)
    {
        bool exhausted = true;
        Events predicate_state = completed;
        for (size_t i = 0; i < source.event_count(); ++i)
        {
            if (source.type(i) && completed.type(i))
            {
                // Group operands/terminators with no trigger are not standalone pending events.
                if (source.type(i) == 16 && (source.condition(i) == 3 || source.condition(i) == 7) && source.event_word(i, 3) == 0)
                {
                    continue;
                }
                if (source.type(i) == 5 && source.condition(i) >= 1 && source.condition(i) <= 4 && !completed.branch_trigger(i))
                {
                    continue;
                }
                if (source.type(i) == 18 || source.type(i) == 20 || source.type(i) == 21)
                {
                    const int flag = source.event_word(i, 3);
                    if (flag >= 1 && flag <= 80 && !completed.flags[size_t(flag - 1)]) { continue; }
                }
                // 41B9A3 scans false predicates without consuming their records.
                if (auto predicate = original_role_predicate(completed, i); predicate && !*predicate)
                {
                    continue;
                }
                if (auto predicate = original_flag_predicate(predicate_state, i); predicate && !*predicate)
                {
                    continue;
                }
                exhausted = false;
                break;
            }
        }
        if (exhausted)
        {
            target = header_next;
        }
    }
    return s2ne::Result<unsigned>::success(target);
}

auto Campaign::completed_story_route(const Events& source, const Events& completed, unsigned header_next) -> unsigned
{
    auto result = try_completed_story_route(source, completed, header_next);
    return std::move(result).value();
}

auto Campaign::selected_route(const Events& completed) const -> unsigned
{
    if (completed.s1_preview_last_stage && completed.stage == completed.s1_preview_last_stage) { return 0; }
    if (is_custom_stage(completed.stage) && (!completed.script_route || *completed.script_route < 201)) { return stage(completed.stage).next; }
    // 420DC3写入4F7CE0后，后续旗标可能已被消耗；优先使用事务保存的路由。
    if (completed.script_route && *completed.script_route > 0) { return unsigned(*completed.script_route); }
    Events source = completed;
    source.load_stage(completed.stage);
    unsigned route = completed_story_route(source, completed);
    return route ? route : stage(completed.stage).next;
}

auto Campaign::try_import_animation_sequences(const std::filesystem::path& path) -> s2ne::Result<bool>
{
    std::ifstream input(path, std::ios::binary);
    if (!input) { return Result<bool>::failure(make_error("Cannot open imported animation sequences: " + path_utf8(path))); }
    const auto json = nlohmann::json::parse(input, nullptr, false);
    ResourceReader palette(pal_), data(prg_);
    const unsigned raw = palette.number(808 + 8 * 64, 4);
    if (!palette || raw < 10) { return Result<bool>::failure(make_error("Invalid animation sequence table address")); }
    const size_t original = raw - 10;
    const unsigned count = data.number(original);
    if (json.is_discarded() || !json.is_object() || !json.contains("base_class_count") || !json.at("base_class_count").is_number_unsigned()
        || json.at("base_class_count").get<uint64_t>() != count || !json.contains("records") || !json.at("records").is_array()
        || json.at("records").empty() || json.at("records").size() > 65535 - count || !data.extent(original + 2, size_t(count) * 208))
    {
        return Result<bool>::failure(make_error("Imported sequences do not extend the current animation table"));
    }
    const size_t added = json.at("records").size(), total = count + added;
    std::vector<uint8_t> table(2 + total * 208);
    const auto put = [](std::vector<uint8_t>& bytes, size_t offset, uint32_t value, unsigned length)
    {
        for (unsigned i = 0; i < length; ++i) { bytes.at(offset + i) = uint8_t(value >> (i * 8)); }
    };
    put(table, 0, unsigned(total), 2);
    std::copy_n(prg_.begin() + original + 2, size_t(count) * 8, table.begin() + 2);
    std::copy_n(prg_.begin() + original + 2 + size_t(count) * 8, size_t(count) * 200, table.begin() + 2 + total * 8);
    for (size_t i = 0; i < added; ++i)
    {
        const auto& record = json.at("records").at(i);
        if (!record.is_object() || !record.contains("id") || !record.at("id").is_number_unsigned() || record.at("id").get<uint64_t>() != count + i + 1)
        {
            return Result<bool>::failure(make_error("Invalid imported animation sequence ID index=" + std::to_string(i)));
        }
        for (const auto& field : { std::pair{ "directory_record", size_t(8) }, std::pair{ "ne_record", size_t(200) } })
        {
            if (!record.contains(field.first) || !record.at(field.first).is_array() || record.at(field.first).size() != field.second)
            {
                return Result<bool>::failure(make_error("Invalid imported animation sequence record index=" + std::to_string(i)));
            }
            const size_t offset = field.second == 8 ? 2 + (count + i) * 8 : 2 + total * 8 + (count + i) * 200;
            for (size_t j = 0; j < field.second; ++j)
            {
                const auto& byte = record.at(field.first).at(j);
                if (!byte.is_number_unsigned() || byte.get<uint64_t>() > 255)
                {
                    return Result<bool>::failure(make_error("Invalid imported animation sequence byte index=" + std::to_string(i)));
                }
                table[offset + j] = uint8_t(byte.get<unsigned>());
            }
        }
    }
    if (prg_.size() > UINT32_MAX - table.size() - 10) { return Result<bool>::failure(make_error("Imported animation table exceeds address range")); }
    std::vector<uint8_t> combined(prg_.begin(), prg_.end()), paletteBytes(pal_.begin(), pal_.end());
    put(paletteBytes, 808 + 8 * 64, uint32_t(combined.size() + 10), 4);
    combined.insert(combined.end(), table.begin(), table.end());
    prg_ = SharedBytes(std::move(combined));
    pal_ = SharedBytes(std::move(paletteBytes));
    return Result<bool>::success(true);
}

auto Campaign::try_animation_sequence_length(unsigned appearance, unsigned sequence) const -> s2ne::Result<unsigned>
{
    size_t index = dword(pal_, 808 + 8 * 64) - 10;
    unsigned count = word(prg_, index);
    if (s1_directions_) { sequence = s1_sequence_index(sequence); }
    if (!appearance || appearance > count || sequence >= 30)
    {
        return s2ne::Result<unsigned>::failure(make_error("Unsupported original grouped appearance sequence"));
    }
    size_t cursor = index + 2 + count * 8 + (appearance - 1) * 200, end = cursor + 200;
    for (unsigned i = 0; i < sequence; ++i)
    {
        while (cursor < end && prg_.at(cursor))
        {
            ++cursor;
        }
        if (++cursor >= end)
        {
            return s2ne::Result<unsigned>::failure(make_error("Missing original grouped sequence"));
        }
    }
    unsigned length = 0;
    while (cursor + length < end && prg_.at(cursor + length))
    {
        ++length;
    }
    if (cursor + length == end)
    {
        return s2ne::Result<unsigned>::failure(make_error("Unterminated original grouped sequence"));
    }
    return s2ne::Result<unsigned>::success(length);
}

auto Campaign::animation_sequence_length(unsigned appearance, unsigned sequence) const -> unsigned
{
    auto result = try_animation_sequence_length(appearance, sequence);
    return std::move(result).value();
}

auto Campaign::try_protagonist_at_exit(const Events& events) const -> s2ne::Result<bool>
{
    unsigned id = events.flags[40] ? 1 : 11;
    const auto manifest = root_ / "content.json";
    if (std::filesystem::exists(manifest))
    {
        std::ifstream input(manifest);
        const auto content = nlohmann::json::parse(input, nullptr, false);
        if (!content.is_object()) { return Result<bool>::failure(make_error("Invalid content manifest")); }
        if (content.contains("protagonist_id"))
        {
            const auto& value = content.at("protagonist_id");
            if (!value.is_number_unsigned() || value.get<uint64_t>() < 1 || value.get<uint64_t>() > 65535)
            {
                return Result<bool>::failure(make_error("Invalid content protagonist identity"));
            }
            id = value.get<unsigned>();
        }
    }
    auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
        {
            return !u.hostile() && u.id == id && living(u);
        });
    if (role == events.units.end())
    {
        return s2ne::Result<bool>::success(false);
    }
    size_t maps = dword(pal_, 808 + 8 * (64 + 6 - 1)) - 15;
    size_t map = maps + dword(prg_, maps + 2 + (events.map_id - 1) * 8);
    int width = int(word(prg_, map)), height = int(word(prg_, map + 2)) * 2;
    if (role->x < 0 || role->y < 0 || role->x >= width - (role->y & 1) || role->y >= height)
    {
        return s2ne::Result<bool>::success(false);
    }
    size_t cell = map + 28 + (size_t(role->y) * width + role->x) * 5;
    unsigned object = word(prg_, cell + 3);
    if (!object)
    {
        return s2ne::Result<bool>::success(false);
    }
    size_t attrs = dword(pal_, 808 + 8 * (64 + 7 - 1)) - 16;
    if (object > word(prg_, attrs + 2))
    {
        return s2ne::Result<bool>::failure(make_error("Invalid original exit object"));
    }
    size_t objects = attrs + 6 + word(prg_, attrs) * 2;
    return s2ne::Result<bool>::success((word(prg_, objects + (object - 1) * 2) >> 8) == 6);
}

auto Campaign::s1_side_cell(unsigned map_id, int x, int y) const -> bool
{
    if (!map_id) { return false; }
    ResourceReader palette(pal_), prg(prg_);
    const auto raw = palette.number(808 + 8 * (64 + 6 - 1), 4);
    if (!palette || raw < 15) { return false; }
    const size_t maps = raw - 15;
    if (map_id > prg.number(maps)) { return false; }
    const size_t map = maps + prg.number(maps + 2 + (map_id - 1) * 8, 4);
    const size_t specials = map + 28 + prg.number(map + 4) * 5 + prg.number(map + 12) * 10;
    const auto count = prg.number(map + 14);
    if (!prg.extent(specials, count * 6)) { return false; }
    for (size_t i = 0; i < count; ++i)
    {
        const size_t at = specials + i * 6;
        if (int(int16_t(prg.number(at))) == x && int(int16_t(prg.number(at + 2))) == y
            && prg.number(at + 4, 1) == 0xff)
        {
            return true;
        }
    }
    return false;
}

auto Campaign::protagonist_at_exit(const Events& events) const -> bool
{
    auto result = try_protagonist_at_exit(events);
    if (!result)
    {
        report_error(result.error());
        return false;
    }
    return result.value();
}

auto Campaign::living(const Events::Unit& u) -> bool { return (u.status_flags & 0x80) && !(u.status_flags & 0x20); }

auto Campaign::absent(std::span<const Events::Unit> roster, int selector) -> bool
{
    if (selector > 0)
    {
        for (const auto& u : roster)
        {
            if (int(u.id) == selector && (u.status_flags & 0x80) && (u.status_flags & 0x20))
            {
                return true;
            }
        }
        return false;
    }
    for (const auto& u : roster)
    {
        if (selector == -1 && u.behavior != 1)
        {
            continue;
        }
        if (selector == -2 && u.runtime_role_selector != 1)
        {
            continue;
        }
        if (selector == -3 && u.runtime_role_selector == 1)
        {
            continue;
        }
        if (living(u))
        {
            return false;
        }
    }
    return true;
}

auto Campaign::evaluate(const Stage& s, std::span<const Events::Unit> allies,
    std::span<const Events::Unit> enemies, const Runtime& rt) -> Decision
{
    if (!rt.idle)
    {
        return {};
    }
    // Demo mode uses a different roster-only rule (4383E0/4384FE).
    if (rt.mode == 1)
    {
        if (absent(allies, 0))
        {
            return { Outcome::defeat, 0 };
        }
        if (absent(enemies, 0))
        {
            return { Outcome::victory, 0 };
        }
        return {};
    }
    if (rt.turn > 99 || (rt.forced_defeat && s.id < 201))
    {
        return { Outcome::defeat, 0 };
    }
    for (int c : s.defeat)
    {
        if ((c == 0 && absent(allies, -1)) || (c >= 1 && c <= 43 && absent(allies, c)) || (c > 100 && c <= 190 && rt.turn >= unsigned(c - 100)))
        {
            return { Outcome::defeat, 0 };
        }
    }
    if (rt.forced_victory && s.id < 201)
    {
        return { Outcome::victory, 0 };
    }
    for (unsigned k = 0; k < 2; ++k)
    {
        if (s.victory[k].empty())
        {
            continue;
        }
        bool all = true;
        for (int c : s.victory[k])
        {
            bool satisfied;
            if (c == 0) { satisfied = absent(enemies, 0); }
            else if (c == 33) { satisfied = absent(enemies, -2); }
            else if (c == 34) { satisfied = absent(enemies, -3); }
            else
            {
                satisfied = ((c >= 1 && c <= 20) || c == 31 || c == 32) && rt.special_condition && rt.special_condition(c);
            }

            if (!satisfied)
            {
                all = false;
                break;
            }
        }
        if (all)
        {
            return { Outcome::victory, k + 1 };
        }
    }
    return {};
}

auto Campaign::victory_events(const Events& events, unsigned group) -> std::vector<size_t>
{
    std::vector<size_t> result;
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.type(i) == 2 && (events.condition(i) == 0 || events.condition(i) == group))
        {
            result.push_back(i);
        }
    }
    return result;
}

auto Campaign::try_plan(const Stage& s, Decision d, std::span<const Events::Unit> allies) -> s2ne::Result<Settlement>
{
    if (d.outcome != Outcome::victory)
    {
        return s2ne::Result<Settlement>::failure(make_error("Cannot settle a non-victory"));
    }
    Settlement p;
    p.stage = s.id;
    p.next = s.next;
    p.group = d.group;
    p.rewards = s.rewards;
    for (size_t i = 0; i < allies.size(); ++i)
    {
        if (living(allies[i]))
        {
            p.survivor_indices.push_back(i);
        }
    }
    return s2ne::Result<Settlement>::success(p);
}

auto Campaign::plan(const Stage& s, Decision d, std::span<const Events::Unit> allies) -> Settlement
{
    auto result = try_plan(s, d, allies);
    return std::move(result).value();
}

auto Campaign::save_request(SavePoint point, unsigned original_mode, unsigned turn) -> std::optional<SaveRequest>
{
    if (point == SavePoint::rotate_previous)
    {
        return SaveRequest{ point, 53, false };
    }
    if (original_mode == 1 || (point == SavePoint::before_stage_story && turn != 1))
    {
        return std::nullopt;
    }
    return SaveRequest{ point, point == SavePoint::before_stage_story ? 51u : 52u, true };
}

auto Campaign::autosave_slot(unsigned original_mode, unsigned turn, bool before_story) -> std::optional<unsigned>
{
    if (original_mode == 1 || (before_story && turn != 1))
    {
        return std::nullopt;
    }
    return before_story ? 51u : 52u;
}

auto Campaign::victory_experience(unsigned xp) -> unsigned { return uint16_t(xp + 30u); }

auto Campaign::try_render_rewards_validated(std::vector<uint8_t>& image, const Stage& s,
    std::span<const Events::Unit> roster) const -> s2ne::Result<bool>
{
    if (image.size() != 640u * 480 * 4)
    {
        return s2ne::Result<bool>::failure(make_error("Invalid campaign framebuffer"));
    }
    for (const auto& r : s.rewards)
    {
        if (r.type != 1 && r.type != 3 && r.type != 4)
        {
            return s2ne::Result<bool>::success(false);
        }
        if (r.type == 4)
        {
            for (int id : r.values)
            {
                if (id < 1 || unsigned(id) > word(items_, 0))
                {
                    return s2ne::Result<bool>::success(false);
                }
            }
        }
    }
    size_t g = dword(pal_, 816) - 57, p = g + dword(cel_, g + 2 + (207 - 142) * 8);
    int left = 320 - int(word(cel_, p) + 1) / 2, top = 240 - int(word(cel_, p + 2) + 1) / 2;
    auto panel_result = draw_original_cel(image, cel_, pal_, 207, left, top, ZeroRun::transparent);
    if (!panel_result)
    {
        return panel_result;
    }
    auto draw = [&](unsigned id, int x, int y, unsigned c)
    {
        font_.draw_original_large(image, font_.text_bytes(id), x, y, c);
    };
    auto title = font_.text_bytes(34);
    font_.draw_original_large(image, title, left + 310 - int(title.size()) * 6, top + 17, 57);
    draw(48, left + 90, top + 57, 54);
    font_.draw_original_large(image, s.name, left + 213, top + 57, 54);
    int y = top + 108;
    for (const auto& r : s.rewards)
    {
        if (r.type == 1)
        {
            size_t j = 0;
            for (int id : r.values)
            {
                auto it = std::find_if(roster.begin(), roster.end(), [&](const auto& u)
                    {
                        return int(u.id) == id && !(u.status_flags & 0x20u);
                    });
                if (it == roster.end()) { continue; }
                if (j == 0) { draw(35, left + 90, y, 119); }
                font_.draw_original_large(image, it->name, left + 205 + int(j % 2) * 163, y + int(j / 2) * 25, 119);
                ++j;
            }
            y += int((j + 1) / 2) * 25;
        }
        if (r.type == 3 && !r.values.empty())
        {
            draw(37, left + 90, top + 330, 119);
            auto value = std::to_string(r.values[0]);
            font_.draw_original_large(image, { value.begin(), value.end() }, left + 220, top + 330, 119);
        }
        if (r.type == 4)
        {
            draw(38, left + 90, y, 119);
            for (size_t j = 0; j < r.values.size(); ++j)
            {
                int x = left + 198 + int(j % 2) * 168, yy = y + int(j / 2) * 30;
                auto icon_result = draw_original_cel(image, cel_, pal_, unsigned(r.values[j]) + 492, x, yy, ZeroRun::transparent);
                if (!icon_result)
                {
                    return icon_result;
                }
                size_t name = 2 + size_t(r.values[j] - 1) * 38 + 2;
                std::vector<uint8_t> text;
                for (size_t k = 0; k < 12 && items_.at(name + k); ++k)
                {
                    text.push_back(items_.at(name + k));
                }
                font_.draw_original_large(image, text, left + 236 + int(j % 2) * 168, yy, 119);
            }
            y += int((r.values.size() + 1) / 2) * 30;
        }
    }
    return s2ne::Result<bool>::success(true);
}

auto Campaign::try_render_rewards(std::vector<uint8_t>& image, const Stage& s,
    std::span<const Events::Unit> roster) const -> s2ne::Result<bool>
{
    auto output = image;
    auto result = try_render_rewards_validated(output, s, roster);
    if (result)
    {
        image.swap(output);
    }
    return result;
}

auto Campaign::render_rewards(std::vector<uint8_t>& image, const Stage& s,
    std::span<const Events::Unit> roster) const -> bool
{
    auto result = try_render_rewards(image, s, roster);
    return std::move(result).value();
}
}    //namespace s2ne
