#include "palette.h"

namespace s2ne
{
auto Palette::palette_bytes() const -> const std::vector<uint8_t>&
{
    if (borrowed_palette_) { return *borrowed_palette_; }
    return owned_palette_;
}

auto Palette::nearest(int red, int green, int blue) const -> int
{
    // sub_463165: cyclic G/R/B tree traversal, strict 32-unit bounds and distance < 11907.
    const std::array<int, 3> target{ green, red, blue };
    int best_distance = 11907, best = 257;
    std::vector<std::pair<int, int>> stack{ { -1, nodes_[0].right } };
    while (!stack.empty())
    {
        auto [axis, node] = stack.back();
        stack.pop_back();
        while (node != 257 && best_distance)
        {
            axis = (axis + 1) % 3;
            const auto& n = nodes_.at(size_t(node));
            if (n.rgb[axis] > target[axis] - 32)
            {
                if (n.rgb[axis] <= target[axis] + 32)
                {
                    stack.emplace_back(axis, n.right);
                    if (n.color >= 32 && n.color <= 254)
                    {
                        int distance = 0;
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            int d = n.rgb[k] - target[k];
                            distance += d * d;
                        }
                        if (distance < best_distance)
                        {
                            best_distance = distance;
                            best = node;
                        }
                    }
                }
                node = n.left;
            }
            else
            {
                node = n.right;
            }
        }
    }
    return nodes_.at(size_t(best)).color;
}

auto Palette::blend_index(unsigned from, unsigned to, int amount) const -> uint8_t
{
    if (from > 255 || to > 255)
    {
        fatal("Original palette blend index");
    }
    if (amount <= 0)
    {
        return uint8_t(from);
    }
    if (amount >= 100)
    {
        return uint8_t(to);
    }
    int rgb[3];
    for (unsigned k = 0; k < 3; ++k)
    {
        rgb[k] = (int(palette_bytes()[from * 3 + k]) * (100 - amount) + int(palette_bytes()[to * 3 + k]) * amount) / 100;
    }
    return uint8_t(nearest(rgb[0], rgb[1], rgb[2]));
}

Palette::Palette(const SharedBytes& palette) : Palette(static_cast<const std::vector<uint8_t>&>(palette))
{
    owned_palette_ = palette;
    borrowed_palette_ = nullptr;
}

Palette::Palette(std::vector<uint8_t>&& palette) : Palette(static_cast<const std::vector<uint8_t>&>(palette))
{
    owned_palette_ = SharedBytes(std::move(palette));
    borrowed_palette_ = nullptr;
}

Palette::Palette(const std::vector<uint8_t>& palette) : borrowed_palette_(&palette)
{
    if (palette.size() < 768)
    {
        fatal("Missing original palette");
    }
    // sub_46340F / sub_462ECB: center-nearest entry first, descending then ascending insertion.
    int center = 0, distance = 512;
    for (int c = 0; c < 256; ++c)
    {
        int d = 0;
        for (int k = 0; k < 3; ++k)
        {
            int v = int(palette[c * 3 + k]) - 31;
            d += v * v;
        }
        if (d < distance)
        {
            distance = d;
            center = c;
        }
    }
    nodes_[0].color = -1;
    nodes_[257].color = -1;
    int next = 1;
    auto insert = [&](int color)
    {
        int id = next++;
        auto& n = nodes_[id];
        n.rgb = { palette[color * 3 + 1], palette[color * 3], palette[color * 3 + 2] };
        n.color = color;
        int parent = 0, node = nodes_[0].right, axis = -1;
        bool right = true;
        while (node != 257)
        {
            parent = node;
            axis = (axis + 1) % 3;
            right = n.rgb[axis] >= nodes_[node].rgb[axis];
            node = right ? nodes_[node].right : nodes_[node].left;
        }
        (right ? nodes_[parent].right : nodes_[parent].left) = id;
    };
    for (int c = center; c >= 0; --c)
    {
        insert(c);
    }
    for (int c = center + 1; c < 256; ++c)
    {
        insert(c);
    }
    auto generate = [&](unsigned table, unsigned target, int amount)
    {
        for (unsigned c = 0; c < 256; ++c)
        {
            if (!amount)
            {
                maps_[table][c] = uint8_t(c);
                continue;
            }
            int rgb[3];
            for (unsigned k = 0; k < 3; ++k)
            {
                rgb[k] = (int(palette[c * 3 + k]) * (100 - amount) + int(palette[target * 3 + k]) * amount) / 100;
            }
            int mapped = nearest(rgb[0], rgb[1], rgb[2]);
            if (mapped < 0 || mapped > 255)
            {
                fatal("Original palette search failed");
            }
            maps_[table][c] = uint8_t(mapped);
        }
    };
    for (unsigned c = 0; c < 256; ++c)
    {
        uint32_t packed = 0;
        for (unsigned k = 0; k < 3; ++k)
        {
            packed |= uint32_t(unsigned(vga_to_u8(palette[c * 3 + k]))) << (k * 8);
        }
        rgb_[c] = packed;
    }
    for (unsigned i = 0; i < maps_.size(); ++i) { generate(i, targets_[i], int(amounts_[i])); }
}

auto Palette::cached(const std::vector<uint8_t>& palette) -> const Palette&
{
    thread_local std::array<uint8_t, 768> key{};
    thread_local std::unique_ptr<Palette> instance;
    if (palette.size() < 768) { fatal("Missing original palette"); }
    if (!instance || !std::equal(key.begin(), key.end(), palette.begin()))
    {
        std::copy_n(palette.begin(), 768, key.begin());
        instance = std::make_unique<Palette>(std::vector<uint8_t>(palette.begin(), palette.begin() + 768));
    }
    return *instance;
}

auto Palette::cycle_due(uint64_t elapsed_ms) const -> bool
{
    constexpr std::array<unsigned, 3> periods{ 16, 9, 9 };
    const auto now = elapsed_ms / 10;
    for (unsigned i = 0; i < periods.size(); ++i)
    {
        if (now < cycle_times_[i] || now - cycle_times_[i] > periods[i]) { return true; }
    }
    return false;
}

auto Palette::cycle_rect(std::vector<uint8_t>& image, int left, int top, int width, int height, uint64_t elapsed_ms) -> void
{
    // 472D78 table4EAF48: 3..10 at >16cs, 11..18 and 19..31 at >9cs.
    constexpr std::array<unsigned, 3> starts{ 3, 11, 19 }, counts{ 8, 8, 13 }, periods{ 16, 9, 9 };
    for (unsigned i = 0; i < 3; ++i)
    {
        uint64_t now = elapsed_ms / 10;
        if (now < cycle_times_[i])
        {
            cycle_times_[i] = now;
            cycle_offsets_[i] = 0;
        }
        else if (now - cycle_times_[i] > periods[i])
        {
            cycle_times_[i] = now;
            cycle_offsets_[i] = (cycle_offsets_[i] + 1) % counts[i];
        }
    }
    if (cycle_offsets_[0] == 0 && cycle_offsets_[1] == 0 && cycle_offsets_[2] == 0)
    {
        return;
    }
    std::array<uint32_t, 128> keys;
    keys.fill(0xFFFFFFFFu);
    std::array<unsigned, 128> rotations{};
    auto bucket = [](uint32_t rgb)
    {
        rgb ^= rgb >> 11;
        rgb *= 0x9E3779B1u;
        return size_t(rgb >> 25);
    };
    for (unsigned i = 0; i < 3; ++i)
    {
        for (unsigned c = starts[i]; c < starts[i] + counts[i]; ++c)
        {
            size_t slot = bucket(rgb_[c]);
            while (keys[slot] != 0xFFFFFFFFu && keys[slot] != rgb_[c]) { slot = (slot + 1) & 127; }
            if (keys[slot] != 0xFFFFFFFFu) { continue; }
            keys[slot] = rgb_[c];
            rotations[slot] = starts[i] + (c - starts[i] + counts[i] - cycle_offsets_[i]) % counts[i];
        }
    }
    const int stride = framebuffer_width(image);
    const int x0 = std::max(0, left);
    const int right = std::min(stride, left + width);
    const int bottom = std::min(framebuffer_height(image), top + height);
    const uint32_t* k = keys.data();
    const unsigned* rot = rotations.data();
    const uint32_t* pal_rgb = rgb_.data();
    uint32_t* pixels = reinterpret_cast<uint32_t*>(image.data());
    for (int y = std::max(0, top); y < bottom; ++y)
    {
        uint32_t* row = pixels + size_t(y) * size_t(stride);
        for (int x = x0; x < right; ++x)
        {
            const uint32_t px = row[x];
            const uint32_t rgb = px & 0x00FFFFFFu;
            size_t slot = bucket(rgb);
            while (k[slot] != 0xFFFFFFFFu && k[slot] != rgb) { slot = (slot + 1) & 127; }
            if (k[slot] == 0xFFFFFFFFu) { continue; }
            row[x] = (px & 0xFF000000u) | pal_rgb[rot[slot]];
        }
    }
}

auto Palette::cycle(std::vector<uint8_t>& image, uint64_t elapsed_ms) -> void { cycle_rect(image, 0, 0, framebuffer_width(image), framebuffer_height(image), elapsed_ms); }

auto Palette::map(unsigned table, unsigned color) const -> uint8_t { return maps_.at(table).at(color); }

auto Palette::transform(std::vector<uint8_t>& image, int first_row, int row_count, unsigned table) const -> void
{
    transform_rect(image, 0, first_row, 640, row_count, table);
}

auto Palette::try_transform_rect(std::vector<uint8_t>& destination, int left, int top, int width, int height, unsigned table, FullWidthCanvas* canvas) const -> Result<bool>
{
    const int stride = framebuffer_width(destination);
    if (!stride || table >= maps_.size())
    {
        return Result<bool>::failure(make_error("Invalid palette effect framebuffer or table"));
    }
    if (canvas && stride == 640 && left == 0 && width == 640)
    {
        return canvas->transform(destination, [&](auto& wide)
            {
                const bool full_height = top == 0 && height == 480;
                return try_transform_rect(wide, 0, full_height ? 0 : top + ui_offset_y(), screen_width, full_height ? screen_height : height, table);
            });
    }
    for (int y = std::max(0, top); y < std::min(framebuffer_height(destination), top + height); ++y)
    {
        for (int x = std::max(0, left); x < std::min(stride, left + width); ++x)
        {
            size_t p = (size_t(y) * stride + x) * 4;
            for (unsigned k = 0; k < 3; ++k)
            {
                const unsigned target = unsigned(vga_to_u8(palette_bytes()[targets_[table] * 3 + k]));
                destination[p + k] = uint8_t((unsigned(destination[p + k]) * (100 - amounts_[table]) + target * amounts_[table]) / 100);
            }
        }
    }
    return Result<bool>::success(true);
}

auto Palette::transform_rect(std::vector<uint8_t>& image, int left, int top, int width, int height, unsigned table, FullWidthCanvas* canvas) const -> void
{
    auto result = try_transform_rect(image, left, top, width, height, table, canvas);
    if (!result)
    {
        fatal(result.error());
    }
}
}    //namespace s2ne
