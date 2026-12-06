#include "worldmap.h"

namespace s2ne
{
auto Worldmap::transition() const -> bool { return presentation_ && (leaving_ || entering_); }

auto Worldmap::channel(unsigned ink, unsigned component) const -> uint8_t
{
    auto dac = uint8_t(palette_[ink * 3 + component] >> 2);
    if (presentation_ && leaving_)
    {
        return uint8_t(unsigned(opening_palette_channel(dac, 63)) * (fade_ << 2) / 255);
    }
    return opening_palette_channel(dac, presentation_ ? fade_ : 60);
}

auto Worldmap::close() -> void
{
    if (presentation_)
    {
        leaving_ = true;
        fade_ = 63;
        presented_ = false;
    }
    else
    {
        closed_ = true;
    }
}

auto Worldmap::center(int x, int y) -> void
{
    x_ = std::clamp(x - 320, 0, int(width_) - 640);
    y_ = std::clamp(y - 240, 0, int(height_) - 480);
}

auto Worldmap::request_scroll(int dx, int dy) -> void
{
    if (presentation_)
    {
        pending_scroll_ = std::pair{ dx, dy };
    }
    else
    {
        scroll(dx, dy);
    }
}

auto Worldmap::scroll(int dx, int dy) -> void
{
    int panX;
    if (dx < 0 && x_ > 0) { panX = dx; }
    else if (dx > 0 && x_ < int(width_) - 640) { panX = dx; }
    else
    {
        panX = 0;
    }

    x_ += panX;
    int panY;
    if (dy < 0 && y_ > 0) { panY = dy; }
    else if (dy > 0 && y_ < int(height_) - 480) { panY = dy; }
    else
    {
        panY = 0;
    }

    y_ += panY;
    if (x_ < 0) { x_ = 0; }
    else if (x_ >= int(width_) - 640) { x_ = std::max(0, int(width_) - 641); }
    if (y_ < 0) { y_ = 0; }
    else if (y_ >= int(height_) - 480) { y_ = std::max(0, int(height_) - 481); }
    hovered_ = 0;
}

auto Worldmap::begin_travel() -> void
{
    auto point = [&](unsigned town)
    {
        const size_t p = 2 + (town - 1) * 14;
        return std::pair{ int(word(towns_, p + 6)), int(word(towns_, p + 8)) };
    };
    const auto [sx, sy] = point(current_);
    const auto [tx, ty] = point(destination_);
    center((sx + tx) / 2, (sy + ty) / 2);
    start_x_ = travel_x_ = sx;
    start_y_ = travel_y_ = sy;
    target_x_ = tx;
    target_y_ = ty;
    travel_done_ = travel_presented_ = false;
    travel_elapsed_ = arrival_frames_ = 0;
    trail_.clear();
    travelling_ = true;
}

auto Worldmap::travel_done() const -> bool { return travel_done_; }

auto Worldmap::text_color(unsigned ink) const -> std::array<uint8_t, 3>
{
    std::array<uint8_t, 3> color{};
    for (unsigned c = 0; c < 3; ++c)
    {
        color[c] = opening_palette_channel(overlay_palette_.at(ink * 3 + c), presentation_ ? fade_ : 60);
        if (presentation_ && leaving_) { color[c] = uint8_t(unsigned(opening_palette_channel(overlay_palette_.at(ink * 3 + c), 63)) * (fade_ << 2) / 255); }
    }
    return color;
}

auto Worldmap::travel_presented() -> void { travel_presented_ = true; }

auto Worldmap::tick_travel(unsigned milliseconds) -> void
{
    travel_elapsed_ += milliseconds;
    if (!travel_presented_ || travel_elapsed_ < 100 || travel_done_) { return; }
    travel_elapsed_ = 0;
    travel_presented_ = false;
    if (travel_x_ == target_x_ && travel_y_ == target_y_)
    {
        if (arrival_frames_) { travel_done_ = true; }
        ++arrival_frames_;
        return;
    }
    trail_.emplace_back(travel_x_, travel_y_);
    const int dx = target_x_ - start_x_, dy = target_y_ - start_y_;
    if (!dx || !dy)
    {
        travel_x_ += std::clamp(target_x_ - travel_x_, -16, 16);
        travel_y_ += std::clamp(target_y_ - travel_y_, -16, 16);
    }
    else if ((target_x_ - travel_x_) * (target_x_ - travel_x_) + (target_y_ - travel_y_) * (target_y_ - travel_y_) < 64)
    {
        travel_x_ = target_x_;
        travel_y_ = target_y_;
    }
    else if ((std::abs(dy) * 100 / std::abs(dx)) > 50)
    {
        travel_y_ += std::clamp(target_y_ - travel_y_, -8, 8);
        travel_x_ = start_x_ + dx * (travel_y_ - start_y_) / dy;
    }
    else
    {
        travel_x_ += std::clamp(target_x_ - travel_x_, -8, 8);
        travel_y_ = start_y_ + dy * (travel_x_ - start_x_) / dx;
    }
}

auto Worldmap::create(const std::filesystem::path& root, Disc domain, std::vector<uint8_t> towns, const Save::State& state) -> Result<Worldmap>
{
    auto image = DiscResources(root).try_dat_entry(domain, 11);
    auto archive = DiscResources(root).try_dat_entry(domain, 7);
    if (!image)
    {
        return Result<Worldmap>::failure(image.error());
    }
    if (!archive)
    {
        return Result<Worldmap>::failure(archive.error());
    }
    const auto& pcx = image.value();
    if (pcx.size() < 897 || pcx[0] != 10 || pcx[2] != 1 || pcx[3] != 8 || pcx[65] != 1 || pcx[pcx.size() - 769] != 12)
    {
        return Result<Worldmap>::failure(make_error("41020B invalid original world PCX11"));
    }
    Worldmap result;
    const auto shared_palette = read_shared_resource(root / "SUPERSP.PAL");
    if (!shared_palette) { return Result<Worldmap>::failure(shared_palette.error()); }
    Palette shades(shared_palette.value());
    for (unsigned ink = 0; ink < 256; ++ink) { result.briefing_shades_[ink] = shades.map(6, ink); }
    for (unsigned c = 0; c < 3; ++c) { result.briefing_target_[c] = uint8_t(unsigned(shared_palette.value().at(32 * 3 + c)) << 2); }
    result.width_ = word(pcx, 8) + 1;
    result.height_ = word(pcx, 10) + 1;
    unsigned stride = word(pcx, 66);
    if (result.width_ < 640 || result.height_ < 480 || result.width_ > 8192 || result.height_ > 8192 || stride < result.width_)
    {
        return Result<Worldmap>::failure(make_error("41020B invalid world dimensions"));
    }
    result.palette_.assign(pcx.end() - 768, pcx.end());
    auto overlay_root = root;
    if (std::filesystem::exists(root / "content.json")) { overlay_root = root.parent_path(); }
    auto overlay_image = DiscResources(overlay_root).try_dat_entry(domain, 11);
    if (!overlay_image) { return Result<Worldmap>::failure(overlay_image.error()); }
    if (overlay_image.value().size() < 769) { return Result<Worldmap>::failure(make_error("World overlay palette missing")); }
    for (unsigned i = 0; i < result.overlay_palette_.size(); ++i) { result.overlay_palette_[i] = uint8_t(overlay_image.value().at(overlay_image.value().size() - 768 + i) >> 2); }
    result.pixels_.resize(size_t(result.width_) * result.height_);
    size_t p = 128, pixel = 0, total = size_t(stride) * result.height_;
    while (pixel < total)
    {
        if (p >= pcx.size() - 769)
        {
            return Result<Worldmap>::failure(make_error("Truncated world PCX"));
        }
        unsigned ink = pcx[p++], count = 1;
        if ((ink & 192) == 192)
        {
            count = ink & 63;
            if (p >= pcx.size() - 769)
            {
                return Result<Worldmap>::failure(make_error("Truncated world run"));
            }
            ink = pcx[p++];
        }
        if (!count || count > total - pixel)
        {
            return Result<Worldmap>::failure(make_error("Invalid world run"));
        }
        while (count--)
        {
            if (pixel % stride < result.width_)
            {
                result.pixels_[(pixel / stride) * result.width_ + pixel % stride] = uint8_t(ink);
            }
            ++pixel;
        }
    }
    const auto& group = archive.value();
    if (group.size() < 50 || word(group, 0) < 6)
    {
        return Result<Worldmap>::failure(make_error("426971 world markers missing"));
    }
    for (unsigned i = 0; i < 2; ++i)
    {
        size_t offset = dword(group, 2 + (4 + i) * 8);
        if (offset > group.size() || group.size() - offset < 5)
        {
            return Result<Worldmap>::failure(make_error("World marker header"));
        }
        auto& icon = result.icons_[i];
        if (group[offset] != 0)
        {
            return Result<Worldmap>::failure(make_error("Unsupported world marker encoding"));
        }
        icon.width = word(group, offset + 1) + 1;
        icon.height = word(group, offset + 3) + 1;
        const size_t minimum_row_bytes = (size_t(icon.width) + 126) / 127;
        if (size_t(icon.height) > (group.size() - offset - 5) / minimum_row_bytes)
        {
            return Result<Worldmap>::failure(make_error("Truncated world marker rows"));
        }
        size_t cursor = offset + 5;
        for (unsigned row = 0; row < icon.height; ++row)
        {
            for (unsigned x = 0; x < icon.width;)
            {
                if (cursor >= group.size())
                {
                    return Result<Worldmap>::failure(make_error("World marker run"));
                }
                unsigned op = group[cursor++], count = op ? op & 127 : 1, ink = 0;
                if (!count || count > icon.width - x)
                {
                    return Result<Worldmap>::failure(make_error("World marker row"));
                }
                if (op && !(op & 128))
                {
                    if (cursor >= group.size())
                    {
                        return Result<Worldmap>::failure(make_error("World marker ink"));
                    }
                    ink = group[cursor++];
                }
                while (count--)
                {
                    if ((op & 128) && cursor >= group.size())
                    {
                        return Result<Worldmap>::failure(make_error("World marker literal"));
                    }
                    icon.pixels.push_back(uint8_t(op & 128 ? group[cursor++] : ink));
                    ++x;
                }
            }
        }
    }
    if (towns.size() < 2 || size_t(word(towns, 0)) * 14 > towns.size() - 2)
    {
        return Result<Worldmap>::failure(make_error("World town records"));
    }
    for (unsigned i = 0; i < word(towns, 0); ++i)
    {
        size_t name = dword(towns, 2 + i * 14);
        if (name >= towns.size() || std::find(towns.begin() + name, towns.end(), uint8_t(0)) == towns.end())
        {
            return Result<Worldmap>::failure(make_error("World town name bounds"));
        }
    }
    result.towns_ = std::move(towns);
    result.delay_ = dword(state.globals_4f7cd0, 32);
    result.current_ = original_stage_id(word(state.globals_4f7cd0, 24));
    result.destination_ = original_stage_id(word(state.globals_4f7cd0, 16));
    if (!result.current_ || result.current_ > word(result.towns_, 0) || !result.destination_ || result.destination_ > word(result.towns_, 0))
    {
        return Result<Worldmap>::failure(make_error("World current/destination town"));
    }
    size_t record = 2 + (result.current_ - 1) * 14;
    result.center(word(result.towns_, record + 6), word(result.towns_, record + 8));
    auto external_group = texture_resources.group_available("worldmap");
    if (!external_group)
    {
        return Result<Worldmap>::failure(external_group.error());
    }
    if (external_group.value())
    {
        auto external = texture_resources.load_image_scaled("worldmap", 11, int(result.width_), int(result.height_));
        if (!external)
        {
            return Result<Worldmap>::failure(external.error());
        }
        result.external_rgba_ = external.value().pixels;
    }
    return Result<Worldmap>::success(std::move(result));
}

auto Worldmap::enable_presentation_timing() -> void
{
    presentation_ = true;
    entering_ = true;
    fade_ = 0;
    presented_ = false;
}

auto Worldmap::frame_presented() -> void { presented_ = true; }

auto Worldmap::fade_level() const -> unsigned { return fade_; }

auto Worldmap::tick(unsigned now) -> void
{
    if (!presented_ || closed_)
    {
        return;
    }
    if (transition())
    {
        if (leaving_ && fade_ == 0)
        {
            closed_ = true;
        }
        else if (leaving_)
        {
            --fade_;
        }
        else if (fade_ == 63)
        {
            entering_ = false;
        }
        else
        {
            ++fade_;
        }
        presented_ = false;
        return;
    }
    if (waiting_ && unsigned(std::abs(int(now) - int(last_scroll_))) < delay_)
    {
        return;
    }
    waiting_ = false;
    int dx;
    if (pointer_x_ < 5) { dx = -4; }
    else if (pointer_x_ > 635) { dx = 4; }
    else
    {
        dx = 0;
    }

    int dy;
    if (pointer_y_ < 5) { dy = -4; }
    else if (pointer_y_ > 475) { dy = 4; }
    else
    {
        dy = 0;
    }

    if (pending_scroll_)
    {
        dx = pending_scroll_->first;
        dy = pending_scroll_->second;
        pending_scroll_.reset();
    }
    if (!dx && !dy)
    {
        return;
    }
    auto previous = viewport();
    scroll(dx, dy);
    if (previous != viewport())
    {
        last_scroll_ = now;
        waiting_ = true;
        presented_ = false;
    }
}

auto Worldmap::closed() const -> bool { return closed_; }

auto Worldmap::hovered() const -> unsigned { return hovered_; }

auto Worldmap::scroll_delay() const -> unsigned { return delay_; }

auto Worldmap::viewport() const -> std::pair<int, int> { return { x_, y_ }; }

auto Worldmap::scan(unsigned code) -> void
{
    if (transition())
    {
        return;
    }
    if (code == 1 || code == 0x1C)
    {
        close();
    }
    else if (code == 0x48)
    {
        request_scroll(0, -4);
    }
    else if (code == 0x50)
    {
        request_scroll(0, 4);
    }
    else if (code == 0x4B)
    {
        request_scroll(-4, 0);
    }
    else if (code == 0x4D)
    {
        request_scroll(4, 0);
    }
    else if (code == 0x47)
    {
        request_scroll(-4, -4);
    }
    else if (code == 0x4F)
    {
        request_scroll(-4, 4);
    }
    else if (code == 0x49)
    {
        request_scroll(4, -4);
    }
    else if (code == 0x51)
    {
        request_scroll(4, 4);
    }
}

auto Worldmap::mouse(int x, int y, bool left, bool right) -> void
{
    if (transition())
    {
        return;
    }
    pointer_x_ = x;
    pointer_y_ = y;
    if (right && (x < 60 || x > 580 || y < 40 || y > 440))
    {
        return;
    }
    if (right)
    {
        close();
        return;
    }
    if (left)
    {
        center(x_ + x, y_ + y);
        hovered_ = 0;
        return;
    }
    hovered_ = 0;
    for (unsigned i = 0; i < word(towns_, 0); ++i)
    {
        size_t p = 2 + i * 14;
        int tx = word(towns_, p + 6), ty = word(towns_, p + 8);
        if (x_ + x >= tx - 20 && x_ + x <= tx + 20 && y_ + y >= ty - 20 && y_ + y <= ty + 20)
        {
            hovered_ = i + 1;
            break;
        }
    }
}

auto Worldmap::draw(const Menu& font, bool markers) const -> std::vector<uint8_t>
{
    std::vector<uint8_t> image(640 * 480 * 4);
    auto put = [&](int x, int y, unsigned ink, bool overlay = true)
    {
        if (x < 0 || x >= 640 || y < 0 || y >= 480)
        {
            return;
        }
        size_t p = (size_t(y) * 640 + x) * 4;
        for (unsigned k = 0; k < 3; ++k)
        {
            image[p + k] = overlay ? text_color(ink)[k] : channel(markers ? ink : briefing_shades_[ink], k);
        }
        image[p + 3] = 255;
    };
    for (int y = 0; y < 480; ++y)
    {
        for (int x = 0; x < 640; ++x)
        {
            if (!external_rgba_.empty())
            {
                const size_t source = (size_t(y + y_) * width_ + x + x_) * 4;
                const size_t destination = (size_t(y) * 640 + x) * 4;
                for (unsigned k = 0; k < 3; ++k)
                {
                    unsigned value = external_rgba_[source + k];
                    if (!markers) { value = (value + briefing_target_[k]) / 2; }
                    if (presentation_)
                    {
                        if (leaving_)
                        {
                            value = value * (63 << 2) / 255;
                        }
                        value = value * (fade_ << 2) / 255;
                    }
                    image[destination + k] = uint8_t(value);
                }
                image[destination + 3] = 255;
            }
            else
            {
                put(x, y, pixels_[size_t(y + y_) * width_ + x + x_], false);
            }
        }
    }
    for (unsigned marker = 0; markers && marker < 2; ++marker)
    {
        const unsigned i = travelling_ ? 1 - marker : marker;
        unsigned town = i ? destination_ : current_;
        size_t p = 2 + (town - 1) * 14;
        int left = int(word(towns_, p + 6)) - x_ - 7, top = int(word(towns_, p + 8)) - y_ - (i ? 30 : 25);
        if (travelling_ && i == 0)
        {
            left = travel_x_ - x_ - 7;
            top = travel_y_ - y_ - 25;
            auto trail = trail_;
            trail.emplace_back(travel_x_, travel_y_);
            for (const auto& [tx, ty] : trail)
            {
                for (int yy = -3; yy <= 2; ++yy)
                {
                    for (int xx = -3; xx <= 2; ++xx)
                    {
                        put(tx - x_ + xx, ty - y_ + yy, 9);
                    }
                }
                for (int yy = -2; yy <= 1; ++yy)
                {
                    for (int xx = -2; xx <= 1; ++xx) { put(tx - x_ + xx, ty - y_ + yy, 3); }
                }
            }
        }
        const auto& icon = icons_[i ? 0 : 1];
        for (unsigned y = 0; y < icon.height; ++y)
        {
            for (unsigned x = 0; x < icon.width; ++x)
            {
                if (unsigned ink = icon.pixels[size_t(y) * icon.width + x])
                {
                    put(left + x, top + y, ink);
                }
            }
        }
    }
    if (travelling_ && arrival_frames_)
    {
        const auto source = image;
        const int left = std::clamp(target_x_ - x_ - 160, 0, 320);
        const int top = std::clamp(target_y_ - y_ - 120, 0, 240);
        for (int y = 0; y < 480; ++y)
        {
            for (int x = 0; x < 640; ++x)
            {
                std::copy_n(source.begin() + (size_t(top + y / 2) * 640 + left + x / 2) * 4, 4,
                    image.begin() + (size_t(y) * 640 + x) * 4);
            }
        }
    }
    if (hovered_)
    {
        size_t record = 2 + (hovered_ - 1) * 14, p = dword(towns_, record);
        if (p < towns_.size())
        {
            auto end = std::find(towns_.begin() + p, towns_.end(), uint8_t(0));
            std::vector<uint8_t> text(towns_.begin() + p, end);
            int x = std::clamp(int(word(towns_, record + 6)) - x_ - int(text.size()) * 4, 0, std::max(0, 639 - int(text.size()) * 8));
            int y = int(word(towns_, record + 8)) - y_ - 24;
            if (y < 0)
            {
                y = 24;
            }
            for (unsigned ink : { 3u, 9u })
            {
                std::vector<uint8_t> mask(image.size());
                int delta = ink == 3 ? 1 : 0;
                font.draw_small(mask, text, x + delta, y + delta, ink);
                for (size_t p = 0; p < mask.size(); p += 4)
                {
                    if (mask[p + 3])
                    {
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            const unsigned alpha = mask[p + 3];
                            image[p + k] = uint8_t((unsigned(text_color(ink)[k]) * alpha + unsigned(image[p + k]) * (255 - alpha) + 127) / 255);
                        }
                        image[p + 3] = 255;
                    }
                }
            }
        }
    }
    return image;
}
}    //namespace s2ne
