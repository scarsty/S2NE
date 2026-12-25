#include "unit_status.h"

namespace s2ne
{
auto UnitStatus::pixel(std::vector<uint8_t>& image, int x, int y, unsigned c) const -> void
{
    if (x < 0 || x >= 640 || y < 0 || y >= 480)
    {
        return;
    }
    size_t p = (size_t(y) * 640 + size_t(x)) * 4;
    for (unsigned k = 0; k < 3; ++k)
    {
        image.at(p + k) = uint8_t(unsigned(pal_.at(c * 3 + k)) * 255 / 63);
    }
    image.at(p + 3) = 255;
}

auto UnitStatus::rectangle(std::vector<uint8_t>& image, int x, int y, int right, int bottom, unsigned c) const -> void
{
    for (int yy = std::max(0, y); yy <= std::min(479, bottom); ++yy)
    {
        for (int xx = std::max(0, x); xx <= std::min(639, right); ++xx)
        {
            pixel(image, xx, yy, c);
        }
    }
}

auto UnitStatus::try_portrait(std::vector<uint8_t>& image, unsigned id, int x, int y) const -> s2ne::Result<bool>
{
    if (!imported_png_directory_.empty()) { return try_draw_imported_portrait(image, id, x, y, true); }
    if (!imported_portraits_.empty())
    {
        ResourceReader reader(imported_portraits_);
        if (!id) { return Result<bool>::success(false); }
        const auto png = s1_png_directory_ / (std::to_string(size_t(id - 1) * 2) + ".png");
        if (!s1_png_directory_.empty() && texture_resources.active() && std::filesystem::is_regular_file(png))
        {
            return texture_resources.draw_group(image, "portraits", (id - 1) * 2 + 1, x, y, {}, nullptr);
        }
        if (size_t(id) * 2 > reader.number(0)) { return Result<bool>::failure(make_error("Invalid imported status portrait ID")); }
        const size_t offset = reader.number(2 + (size_t(id) * 2 - 1) * 8, 4);
        return draw_original_sprite(image, imported_portraits_, imported_palette_, offset, true, x, y, ZeroRun::transparent);
    }
    if (!id || size_t(id) * 2 > word(cel_, heads_))
    {
        return s2ne::Result<bool>::failure(make_error("Invalid original portrait ID"));
    }
    // 4461D5/445D38 select the second (small) image of each portrait pair.
    size_t p = heads_ + dword(cel_, heads_ + 2 + (size_t(id) * 2 - 1) * 8);
    return draw_original_sprite(image, cel_, pal_, p, true, x, y, ZeroRun::transparent);
}

auto UnitStatus::try_import_png_portraits(const std::filesystem::path& directory) -> Result<bool>
{
    std::ifstream input(directory / "manifest.json");
    const auto manifest = nlohmann::json::parse(input, nullptr, false);
    if (!manifest.is_object() || !manifest.contains("count") || !manifest.at("count").is_number_unsigned()
        || manifest.at("count").get<uint64_t>() == 0 || manifest.at("count").get<uint64_t>() > 65535)
    {
        return Result<bool>::failure(make_error("Invalid imported PNG portrait manifest"));
    }
    for (unsigned i = 0; i < manifest.at("count").get<unsigned>(); ++i)
    {
        auto loaded = TextureResources::load_file_scaled(directory / (std::to_string(i * 2) + ".png"), 92, 111);
        if (!loaded) { return Result<bool>::failure(loaded.error()); }
    }
    imported_png_directory_ = directory;
    cached_input_.clear();
    cached_output_.clear();
    return Result<bool>::success(true);
}

auto UnitStatus::try_draw_imported_portrait(std::vector<uint8_t>& image, unsigned id, int x, int y, bool small) const -> Result<bool>
{
    if (!id || imported_png_directory_.empty()) { return Result<bool>::failure(make_error("Missing imported PNG portrait identity")); }
    const auto path = imported_png_directory_ / (std::to_string((id - 1) * 2) + ".png");
    auto loaded = small ? TextureResources::load_file_scaled(path, 92, 111) : TextureResources::load_file(path);
    if (!loaded) { return Result<bool>::failure(loaded.error()); }
    const auto& source = loaded.value();
    const int stride = framebuffer_width(image), height = framebuffer_height(image);
    if (!stride) { return Result<bool>::failure(make_error("Invalid portrait framebuffer")); }
    for (int row = 0; row < source.height; ++row)
    {
        for (int col = 0; col < source.width; ++col)
        {
            if (x + col < 0 || x + col >= stride || y + row < 0 || y + row >= height) { continue; }
            const size_t from = (size_t(row) * source.width + col) * 4;
            const size_t to = (size_t(y + row) * stride + x + col) * 4;
            const unsigned alpha = source.pixels[from + 3];
            for (unsigned channel = 0; channel < 3; ++channel)
            {
                image[to + channel] = uint8_t((unsigned(source.pixels[from + channel]) * alpha + unsigned(image[to + channel]) * (255 - alpha) + 127) / 255);
            }
            image[to + 3] = uint8_t(alpha + unsigned(image[to + 3]) * (255 - alpha) / 255);
        }
    }
    return Result<bool>::success(true);
}

auto UnitStatus::try_import_portraits(const std::filesystem::path& directory) -> Result<bool>
{
    auto portraits = read_resource(directory / "portraits.bin"), palette = read_resource(directory / "portraits.pal");
    if (!portraits) { return Result<bool>::failure(portraits.error()); }
    if (!palette) { return Result<bool>::failure(palette.error()); }
    ResourceReader reader(portraits.value());
    const unsigned count = reader.number(0);
    if (!count || (count & 1) || palette.value().size() < 768 || !reader.extent(2, size_t(count) * 8))
    {
        return Result<bool>::failure(make_error("Invalid imported portrait directory or palette"));
    }
    for (unsigned i = 0; i < count; ++i)
    {
        const size_t offset = reader.number(2 + size_t(i) * 8, 4), length = reader.number(6 + size_t(i) * 8, 4);
        if (offset < 2 + size_t(count) * 8 || length < 5 || !reader.extent(offset, length))
        {
            return Result<bool>::failure(make_error("Invalid imported portrait extent index=" + std::to_string(i)));
        }
        const unsigned type = reader.number(offset, 1), width = reader.number(offset + 1) + 1, height = reader.number(offset + 3) + 1;
        if (type > 1 || width > 640 || height > 480)
        {
            return Result<bool>::failure(make_error("Invalid imported portrait geometry index=" + std::to_string(i)));
        }
        std::vector<uint8_t> image(640 * 480 * 4);
        auto decoded = draw_original_sprite(image, std::span<const uint8_t>(portraits.value()).subspan(offset, length),
            palette.value(), 0, true, 0, 0, ZeroRun::transparent);
        if (!decoded) { return decoded; }
    }
    imported_portraits_ = SharedBytes(std::move(portraits).value());
    imported_palette_ = SharedBytes(std::move(palette).value());
    const auto pngs = directory / "texture" / "portraits";
    if (std::filesystem::is_directory(pngs)) { s1_png_directory_ = pngs; }
    cached_input_.clear();
    cached_output_.clear();
    return Result<bool>::success(true);
}

auto UnitStatus::portrait(std::vector<uint8_t>& image, unsigned id, int x, int y) const -> void
{
    auto result = try_portrait(image, id, x, y);
    if (!result)
    {
        report_error(result.error());
    }
}

auto UnitStatus::bytes(const std::string& s) -> std::vector<uint8_t> { return { s.begin(), s.end() }; }

UnitStatus::UnitStatus(SharedBytes cel, SharedBytes pal) : cel_(std::move(cel)), pal_(std::move(pal)) {}

auto UnitStatus::initialize() -> s2ne::Result<bool>
{
    pal_.mutable_at(0) = pal_.mutable_at(1) = pal_.mutable_at(2) = 0;
    heads_ = dword(pal_, 808 + 2 * 8) - 58;
    if (heads_ + 2 > cel_.size())
    {
        return s2ne::Result<bool>::failure(make_error("Invalid original portrait archive"));
    }

    return s2ne::Result<bool>::success(true);
}

UnitStatus::UnitStatus(const std::filesystem::path& root) : UnitStatus(std::move(*create(root).value()))
{
}

auto UnitStatus::create(const std::filesystem::path& root) -> s2ne::Result<std::unique_ptr<UnitStatus>>
{
    auto cel = read_shared_resource(root / "SUPERSP.CEL");
    if (!cel) { return s2ne::Result<std::unique_ptr<UnitStatus>>::failure(cel.error()); }
    auto pal = read_shared_resource(root / "SUPERSP.PAL");
    if (!pal) { return s2ne::Result<std::unique_ptr<UnitStatus>>::failure(pal.error()); }
    if (pal.value().size() < 828) { return s2ne::Result<std::unique_ptr<UnitStatus>>::failure(make_error("Truncated status palette")); }
    auto result = std::unique_ptr<UnitStatus>(new UnitStatus(std::move(cel).value(), std::move(pal).value()));
    auto ready = result->initialize();
    if (!ready)
    {
        return s2ne::Result<std::unique_ptr<UnitStatus>>::failure(ready.error());
    }
    return s2ne::Result<std::unique_ptr<UnitStatus>>::success(std::move(result));
}

auto UnitStatus::missing_bar(int current, int limit) -> int
{
    return !current || !limit ? 107 : int((int64_t(limit) - current) * 107 / limit);
}

auto UnitStatus::try_draw_exchange(const Menu& font, std::vector<uint8_t>& image,
    const Events::Unit& actor, const Events::Unit& target, int panel_y, ExchangeValues values) const -> s2ne::Result<bool>
{
    if (image.size() != 640 * 480 * 4 || (panel_y != 0 && panel_y != 363))
    {
        return s2ne::Result<bool>::failure(make_error("Invalid exchange framebuffer or panel position"));
    }
    auto panel = draw_original_cel(image, cel_, pal_, 142, 0, panel_y, ZeroRun::opaque);
    if (!panel) { return panel; }
    const std::array<const Events::Unit*, 2> units{ &actor, &target };
    for (unsigned side = 0; side < 2; ++side)
    {
        const auto& unit = *units[side];
        auto portrait_result = try_portrait(image, unit.portrait, side ? 539 : 9, panel_y + 4);
        if (!portrait_result) { return portrait_result; }
        const unsigned ink = unit.hostile() ? 58 : 169;
        auto name = font.try_draw_original_large(image, unit.name, side ? 520 - int(unit.name.size()) * 12 : 116, panel_y + 10, ink);
        if (!name) { return name; }
        auto title = unit.profession;
        const auto level = bytes(" " + std::to_string(unit.level));
        title.insert(title.end(), level.begin(), level.end());
        const auto& suffix = font.text_bytes(113);
        title.insert(title.end(), suffix.begin(), suffix.end());
        auto heading = font.try_draw_small_validated(image, title, side ? 520 - int(title.size()) * 8 : 117, panel_y + 36, ink, true);
        if (!heading) { return heading; }
        auto label = font.try_draw_small_validated(image, bytes("HP"), side ? 505 : 119, panel_y + 96, 99, true);
        if (!label) { return label; }
        const auto hp = bytes(std::to_string(unit.hp) + "/" + std::to_string(unit.max_hp));
        auto health = font.try_draw_small_validated(image, hp, side ? 497 - int(hp.size()) * 8 : 141, panel_y + 89, 99, true);
        if (!health) { return health; }
        if (unit.hp < unit.max_hp || !unit.hp)
        {
            const int gap = missing_bar(unit.hp, unit.max_hp);
            const int left = side ? 377 : 262 - gap;
            const int right = side ? 377 + gap : 262;
            rectangle(image, left, panel_y + 105, right, panel_y + 105, 221);
            rectangle(image, left, panel_y + 106, right, panel_y + 107, 43);
            rectangle(image, left, panel_y + 108, right, panel_y + 110, 46);
        }
        const int damage = side ? values.counter_damage : values.damage;
        const int chance = side ? values.counter_chance : values.chance;
        if (!chance || (side && !damage)) { continue; }
        if (damage > 0)
        {
            auto icon = draw_original_cel(image, cel_, pal_, 192, side ? 366 : 120, panel_y + 62, ZeroRun::opaque);
            if (!icon) { return icon; }
            auto number = font.try_draw_small_validated(image, bytes(std::to_string(damage)), side ? 399 : 151, panel_y + 64, 137, true);
            if (!number) { return number; }
        }
        auto icon = draw_original_cel(image, cel_, pal_, 193, side ? 439 : 193, panel_y + 62, ZeroRun::opaque);
        if (!icon) { return icon; }
        auto number = font.try_draw_small_validated(image, bytes(std::to_string(chance)), side ? 472 : 226, panel_y + 64, 137, true);
        if (!number) { return number; }
    }
    return s2ne::Result<bool>::success(true);
}

auto UnitStatus::try_draw_status_chain(const Menu& font, std::vector<uint8_t>& image, const Events::Unit& u,
    int x_base, int y_base) const -> s2ne::Result<bool>
{
    if (image.size() != 640 * 480 * 4)
    {
        return s2ne::Result<bool>::failure(make_error("Invalid status framebuffer"));
    }
    const std::array<int, 4> current{ u.hp, u.mp, u.st, u.action_points };
    const std::array<int, 4> limit{ u.max_hp, u.max_mp, u.max_st, u.base_action_points };
    const std::array<int, 4> gate_current{ u.hp, u.mp, u.st, u.action_points };
    const std::array<int, 4> gate_limit{ u.max_hp, u.max_mp, u.max_st, u.base_action_points };
    const std::array<int, 4> y_offsets{ 6, 0x17, 0x28, 0x39 };
    const std::array<const char*, 4> labels{ "HP", "MP", "ST", "AP" };
    auto small = [&](const std::vector<uint8_t>& text, int x, int y, unsigned color)
    {
        return font.try_draw_small_validated(image, text, x, y, color, true);
    };
    for (unsigned row = 0; row < 4; ++row)
    {
        const int y = y_base + y_offsets[row];
        auto label = small(bytes(labels[row]), x_base + 0x0D, y, 187);
        if (!label) { return label; }
        auto value = small(bytes(std::to_string(current[row])), x_base + 0xB8, y, 79);
        if (!value) { return value; }
        auto separator = small(bytes("/"), x_base + 0xD8, y, 79);
        if (!separator) { return separator; }
        auto maximum = std::to_string(limit[row]);
        if (row == 3 && u.carry_points > 0) { maximum += "+" + std::to_string(u.carry_points); }
        auto maximum_text = small(bytes(maximum), x_base + 0xE0, y, 79);
        if (!maximum_text) { return maximum_text; }
        if (gate_current[row] < gate_limit[row] || !current[row])
        {
            const int gap = missing_bar(current[row], limit[row]);
            const int right = x_base + 0x9F;
            const int top = y + 5;
            rectangle(image, right - gap, top, right, top, 221);
            rectangle(image, right - gap, top + 1, right, top + 2, 43);
            rectangle(image, right - gap, top + 3, right, top + 5, 46);
        }
    }
    const std::array<unsigned, 6> labels_id{ 7, 8, 10, 11, 9, 12 };
    const std::array<int, 6> values{ u.attack, u.defense, u.strikeback, u.sp, u.tactics, u.fencing };
    for (unsigned i = 0; i < 6; ++i)
    {
        const int column = i < 3 ? 0 : 0x41;
        const int y = y_base + 9 + int(i % 3) * 0x16;
        auto label = small(font.text_bytes(labels_id[i]), x_base + 0x10B + column, y, 54);
        if (!label) { return label; }
        int adjustment = 0;
        if (i % 3 == 0) { adjustment = 1; }
        else if (i % 3 == 2) { adjustment = -1; }
        auto value = small(bytes(std::to_string(values[i])), x_base + 0x131 + column, y + adjustment, 202);
        if (!value) { return value; }
    }
    return s2ne::Result<bool>::success(true);
}

auto UnitStatus::try_draw_report(const Menu& font, std::vector<uint8_t>& image, const Events::Unit& u,
    int x_base, int y_base, bool alternate_context) const -> s2ne::Result<bool>
{
    if (image.size() != 640 * 480 * 4)
    {
        return s2ne::Result<bool>::failure(make_error("Invalid status framebuffer"));
    }
    auto portrait_result = try_portrait(image, u.portrait, x_base + 0x15, y_base + 0x14);
    if (!portrait_result)
    {
        return portrait_result;
    }
    if (!(u.status_flags & 0x10))
    {
        auto name = font.try_draw_original_large(image, u.name, x_base + 0x82, y_base + 0x16, alternate_context ? 60 : 167);
        if (!name) { return name; }
    }
    auto title = u.profession;
    auto level = bytes(" " + std::to_string(u.level));
    title.insert(title.end(), level.begin(), level.end());
    auto suffix = font.text_bytes(113);
    title.insert(title.end(), suffix.begin(), suffix.end());
    auto heading = font.try_draw_original_large(image, title, x_base + 0x204 - int(title.size()) * 12, y_base + 0x16, 179);
    if (!heading) { return heading; }
    auto status = try_draw_status_chain(font, image, u, x_base + 0x7B, y_base + 0x36);
    if (!status)
    {
        return status;
    }
    return s2ne::Result<bool>::success(true);
}

auto UnitStatus::try_draw(const Menu& font, std::vector<uint8_t>& image, const Events::Unit& u, int panel_y,
    bool alternate_context) const -> s2ne::Result<bool>
{
    if (image.size() != 640 * 480 * 4)
    {
        return s2ne::Result<bool>::failure(make_error("Invalid status framebuffer"));
    }
    auto portrait_result = try_portrait(image, u.portrait, 7, panel_y + 3);
    if (!portrait_result) { return portrait_result; }
    if (!(u.status_flags & 0x10))
    {
        auto name = font.try_draw_original_large(image, u.name, 111, panel_y + 7, alternate_context ? 60 : 167);
        if (!name) { return name; }
    }
    auto title = u.profession;
    const auto level = bytes(" " + std::to_string(u.level));
    title.insert(title.end(), level.begin(), level.end());
    const auto suffix = font.text_bytes(113);
    title.insert(title.end(), suffix.begin(), suffix.end());
    auto heading = font.try_draw_small_validated(image, title, 276, panel_y + 11, 178, true);
    if (!heading) { return heading; }
    auto label = font.try_draw_small_validated(image, font.text_bytes(4), 408, panel_y + 11, 178, true);
    if (!label) { return label; }
    auto experience = font.try_draw_small_validated(image, bytes(std::to_string(u.experience)), 449, panel_y + 11, 60, true);
    if (!experience) { return experience; }
    return try_draw_status_chain(font, image, u, 104, panel_y + 33);
}

auto UnitStatus::draw(const Menu& font, std::vector<uint8_t>& image, const Events::Unit& u, int panel_y, bool alternate_context) const -> void
{
    if (image.size() != 640u * 480 * 4 || (panel_y != 0 && panel_y != 363))
    {
        report_error(make_error("Invalid status framebuffer or panel position"));
        return;
    }
    if (texture_resources.active())
    {
        auto result = try_draw(font, image, u, panel_y, alternate_context);
        if (!result) { report_error(result.error()); }
        return;
    }
    const std::array<int64_t, 26> fields{ u.portrait, u.status_flags, u.level, u.experience,
        u.hp, u.mp, u.st, u.action_points, u.max_hp, u.max_mp, u.max_st, u.base_action_points,
        u.carry_points, u.attack, u.defense, u.strikeback, u.sp, u.tactics, u.fencing,
        panel_y, alternate_context, font.small_font, font.simplified_chinese,
        false, texture_resources.font_ready(), texture_resources.small_font_ready() };
    const size_t offset = size_t(panel_y) * 640 * 4, extent = 117u * 640 * 4;
    const auto first = image.begin() + offset;
    if (cached_font_ == &font && !cached_output_.empty() && fields == cached_fields_ && u.name == cached_name_ && u.profession == cached_profession_
        && std::equal(cached_input_.begin(), cached_input_.end(), first))
    {
        std::copy(cached_output_.begin(), cached_output_.end(), first);
        return;
    }
    auto staged = image;
    auto result = try_draw(font, staged, u, panel_y, alternate_context);
    if (result)
    {
        cached_input_.assign(first, first + extent);
        cached_output_.assign(staged.begin() + offset, staged.begin() + offset + extent);
        cached_fields_ = fields;
        cached_font_ = &font;
        cached_name_ = u.name;
        cached_profession_ = u.profession;
        image.swap(staged);
    }
    else
    {
        report_error(result.error());
    }
}
}    //namespace s2ne
