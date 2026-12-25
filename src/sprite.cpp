#include "sprite.h"

namespace s2ne
{
auto draw_original_sprite(std::vector<uint8_t>& image, std::span<const uint8_t> bytes,
    std::span<const uint8_t> palette, size_t position, bool typed, int left, int top, ZeroRun zero, std::vector<uint8_t>* indexed) -> Result<bool>
{
    const int stride = framebuffer_width(image);
    if (!stride || palette.size() < 768 || (indexed && indexed->size() != image.size() / 4))
    {
        return Result<bool>::failure(make_error("Invalid original sprite framebuffer/palette"));
    }
    if (texture_resources.active() && typed && palette.size() >= 828 && bytes.size() > 17 && bytes[16] == 'C' && std::equal(bytes.begin() + 8, bytes.begin() + 16, "SuperSp_"))
    {
        ResourceReader pal(palette), archive(bytes);
        const size_t address = pal.number(824, 4);
        if (address >= 58)
        {
            const size_t group = address - 58;
            const unsigned count = archive.number(group);
            for (unsigned id = 0; id < count; ++id)
            {
                if (group + archive.number(group + 2 + size_t(id) * 8, 4) != position) { continue; }
                return texture_resources.draw_group(image, "portraits", id, left, top, palette, nullptr);
            }
        }
    }
    ResourceReader reader(bytes);
    unsigned type = typed ? reader.number(position++, 1) : 0;
    unsigned width = reader.number(position) + 1, height = reader.number(position + 2) + 1;
    position += 4;
    if (!reader || type > 1)
    {
        return Result<bool>::failure(make_error("Invalid original sprite header"));
    }
    const size_t minimum_row_bytes = type ? width : (size_t(width) + 126) / 127;
    if (position > bytes.size() || size_t(height) > (bytes.size() - position) / minimum_row_bytes)
    {
        return Result<bool>::failure(make_error("Truncated original sprite rows"));
    }
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width;)
        {
            unsigned op = type ? 0x81 : reader.number(position++, 1);
            unsigned count = op ? op & 127 : 1;
            if (!reader || !count || count > width - x)
            {
                return Result<bool>::failure(make_error("Invalid original sprite run"));
            }
            unsigned repeat = op && !(op & 128) ? reader.number(position++, 1) : 0;
            while (count--)
            {
                unsigned ink = op & 128 ? reader.number(position++, 1) : repeat;
                if (!reader)
                {
                    return Result<bool>::failure(reader.error());
                }
                int dx = left + int(x++), dy = top + int(y);
                // Keep the existing raw typed-image index mask distinct from RLE literals.
                // 原版零游程始终表示底图透明，不能覆盖页面下方的已有像素。
                bool skip = !ink && (type || (zero == ZeroRun::transparent && !(op & 128)));
                if (skip || dx < 0 || dx >= stride || dy < 0 || dy >= framebuffer_height(image))
                {
                    continue;
                }
                size_t dst = (size_t(dy) * stride + dx) * 4;
                if (indexed) { (*indexed)[dst / 4] = uint8_t(ink); }
                for (unsigned k = 0; k < 3; ++k)
                {
                    image[dst + k] = uint8_t(std::min(255u, unsigned(palette[ink * 3 + k]) * 255 / 63));
                }
                image[dst + 3] = 255;
            }
        }
    }
    return Result<bool>::success(true);
}

auto draw_original_cel_legacy(std::vector<uint8_t>& image, std::span<const uint8_t> cel,
    std::span<const uint8_t> palette, unsigned id, int left, int top, ZeroRun zero, std::vector<uint8_t>* indexed) -> Result<bool>
{
    ResourceReader pal(palette), data(cel);
    unsigned address = pal.number(816, 4);
    if (!pal || address < 57 || id < 142)
    {
        return Result<bool>::failure(make_error("Invalid original CEL directory"));
    }
    size_t group = address - 57;
    unsigned count = data.number(group);
    if (id - 142 >= count)
    {
        return Result<bool>::failure(make_error("Invalid original CEL ID"));
    }
    size_t directory = group + 2 + size_t(id - 142) * 8;
    size_t offset = data.number(directory, 4), length = data.number(directory + 4, 4);
    if (!data || !data.extent(group + offset, length) || length < 4)
    {
        return Result<bool>::failure(make_error("Invalid original CEL extent"));
    }
    return draw_original_sprite(image, cel.subspan(group + offset, length), palette, 0, false, left, top, zero, indexed);
}

auto draw_original_panel_shadow(std::vector<uint8_t>& image, const std::vector<uint8_t>& palette,
    int width, int height, int x, int y, std::vector<uint8_t>* indexed) -> Result<bool>
{
    if (image.size() != 640u * 480 * 4 || palette.size() < 768 || (indexed && indexed->size() != 640u * 480))
    {
        return Result<bool>::failure(make_error("424D47 invalid framebuffer or palette"));
    }
    const int side_height = height - 10;
    if (side_height <= 0 || side_height > 468 || width <= 0 || width > 630) { return Result<bool>::success(false); }
    if (x < 8 && y + side_height + 18 >= 479) { return Result<bool>::success(false); }
    const auto& shades = Palette::cached(palette);
    thread_local std::array<uint8_t, 768> shadow_key{};
    thread_local std::unordered_map<uint32_t, uint32_t> shadow_lut;
    if (shadow_lut.empty() || !std::equal(shadow_key.begin(), shadow_key.end(), palette.begin()))
    {
        std::copy_n(palette.begin(), 768, shadow_key.begin());
        shadow_lut.clear();
        for (unsigned ink = 0; ink < 256; ++ink)
        {
            const uint32_t src = (unsigned(palette[ink * 3]) * 255 / 63)
                | ((unsigned(palette[ink * 3 + 1]) * 255 / 63) << 8)
                | ((unsigned(palette[ink * 3 + 2]) * 255 / 63) << 16);
            const unsigned mapped = shades.map(6, ink);
            const uint32_t dst = (unsigned(palette[mapped * 3]) * 255 / 63)
                | ((unsigned(palette[mapped * 3 + 1]) * 255 / 63) << 8)
                | ((unsigned(palette[mapped * 3 + 2]) * 255 / 63) << 16);
            shadow_lut.emplace(src, dst);
        }
    }
    const std::array<unsigned, 3> fallback{
        unsigned(palette[32 * 3]) * 255 / 63,
        unsigned(palette[32 * 3 + 1]) * 255 / 63,
        unsigned(palette[32 * 3 + 2]) * 255 / 63
    };
    for (int row = y + 8; row < y + side_height + 16; ++row)
    {
        const int left = x < 8 ? 0 : x - 8;
        int right = left + 8;
        if (row >= y + side_height + 8) { right = left + width; }
        else if (x < 8) { continue; }
        for (int column = left; column < right; ++column)
        {
            if (column < 0 || column >= 640 || row < 0 || row >= 480) { continue; }
            const size_t pixel = size_t(row) * 640 + column, p = pixel * 4;
            if (indexed)
            {
                const unsigned mapped = shades.map(6, indexed->at(pixel));
                indexed->at(pixel) = uint8_t(mapped);
                for (unsigned k = 0; k < 3; ++k) { image[p + k] = uint8_t(unsigned(palette[mapped * 3 + k]) * 255 / 63); }
                continue;
            }
            const uint32_t rgb = image[p] | (uint32_t(image[p + 1]) << 8) | (uint32_t(image[p + 2]) << 16);
            if (auto found = shadow_lut.find(rgb); found != shadow_lut.end())
            {
                image[p] = uint8_t(found->second);
                image[p + 1] = uint8_t(found->second >> 8);
                image[p + 2] = uint8_t(found->second >> 16);
            }
            else
            {
                for (unsigned k = 0; k < 3; ++k) { image[p + k] = uint8_t((unsigned(image[p + k]) + fallback[k]) / 2); }
            }
        }
    }
    return Result<bool>::success(true);
}

auto draw_original_cel_shadow(std::vector<uint8_t>& image, std::span<const uint8_t> cel,
    const std::vector<uint8_t>& palette, unsigned id, int x, int y, std::vector<uint8_t>* indexed) -> Result<bool>
{
    if (palette.size() < 820 || id < 142) { return Result<bool>::failure(make_error("424D47 invalid CEL directory")); }
    ResourceReader pal(palette), data(cel);
    const size_t group = pal.number(816, 4) - 57;
    if (!data.extent(group, 2) || id - 142 >= data.number(group)) { return Result<bool>::failure(make_error("424D47 invalid CEL ID")); }
    const size_t panel = group + data.number(group + 2 + size_t(id - 142) * 8, 4);
    if (!data.extent(panel, 4)) { return Result<bool>::failure(make_error("424D47 invalid CEL extent")); }
    return draw_original_panel_shadow(image, palette, int(data.number(panel)) + 1, int(data.number(panel + 2)) + 1, x, y, indexed);
}

auto draw_original_cel(std::vector<uint8_t>& image, std::span<const uint8_t> cel,
    std::span<const uint8_t> palette, unsigned id, int left, int top, ZeroRun zero, std::vector<uint8_t>* indexed) -> Result<bool>
{
    auto available = texture_resources.has_ui(id);
    if (!available) { return Result<bool>::failure(available.error()); }
    if (!available.value()) { return draw_original_cel_legacy(image, cel, palette, id, left, top, zero, indexed); }
    return texture_resources.draw_ui(image, id, left, top, palette, indexed);
}
}    //namespace s2ne
