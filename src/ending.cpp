#include "ending.h"
#include "text_encoding.h"

namespace s2ne
{
auto Ending::initialize_story() -> Result<bool>
{
    if ((events_.stage != 35 && events_.stage != 52) || events_.stage == events_.s1_preview_last_stage)
    {
        return Result<bool>::failure(make_error("S1 ending unavailable for this chapter"));
    }
    auto loaded = read_resource(root_ / "texture" / "ending" / "story.bin");
    if (!loaded) { return Result<bool>::failure(loaded.error()); }
    const auto& bytes = loaded.value();
    ResourceReader directory(bytes);
    const unsigned count = directory.number(0);
    if (count != 6 || !directory.extent(2, 12 * count))
    {
        return Result<bool>::failure(make_error("Invalid S1 STORY.BIN directory"));
    }
    const auto record = [&](unsigned id) -> Result<std::pair<size_t, size_t>>
    {
        const size_t entry = 2 + size_t(id - 1) * 12;
        const size_t offset = directory.number(entry, 4), size = directory.number(entry + 4, 4);
        if (offset < 2 + 12 * count || !directory.extent(offset, size))
        {
            return Result<std::pair<size_t, size_t>>::failure(make_error("Invalid S1 STORY.BIN record " + std::to_string(id)));
        }
        return Result<std::pair<size_t, size_t>>::success({ offset, size });
    };
    const auto copy_text = [&](size_t begin, size_t end, std::vector<uint8_t>& target) -> bool
    {
        const auto first = bytes.begin() + begin, last = bytes.begin() + end;
        const auto nul = std::find(first, last, uint8_t{});
        if (nul == last) { return false; }
        target.assign(first, nul);
        return true;
    };
    const auto append = [&](StoryPage phase) -> Result<bool>
    {
        auto name = std::to_string(phase.image) + ".png";
        if (phase.cast) { name = "cast-" + name; }
        auto still = TextureResources::load_file(root_ / "texture" / "ending" / name);
        if (!still) { return Result<bool>::failure(still.error()); }
        const int height = phase.cast ? 1152 : 480;
        if (still.value().width != 640 || still.value().height != height)
        {
            return Result<bool>::failure(make_error("Invalid S1 ending illustration dimensions"));
        }
        sequence_.push_back(Page{ .illustration = int(illustrations_.size()) });
        illustrations_.push_back(std::move(still).value().pixels);
        story_pages_.push_back(std::move(phase));
        return Result<bool>::success(true);
    };
    const auto story = [&](unsigned id, unsigned image, unsigned music = 0) -> Result<bool>
    {
        auto range = record(id);
        if (!range) { return Result<bool>::failure(range.error()); }
        const auto [offset, size] = range.value();
        StoryPage phase{ .image = image, .record = id, .music = music };
        if (!copy_text(offset, offset + size, phase.body))
        {
            return Result<bool>::failure(make_error("Invalid S1 ending narration"));
        }
        return append(std::move(phase));
    };
    background_.assign(640 * 480 * 4, 0);
    if (events_.stage == 35)
    {
        // 629D8 先播 DAT25，随后播放两张旁白静画，最后由 64DE5 载入第 52 关。
        auto movie = read_resource(root_ / "texture" / "ending" / "movie-1.flc");
        if (!movie) { return Result<bool>::failure(movie.error()); }
        auto decoded = Flic::create(std::move(movie).value());
        if (!decoded) { return Result<bool>::failure(decoded.error()); }
        s1_movie_ = std::move(decoded).value();
        sequence_.push_back(Page{ .movie = 1 });
        auto first = story(4, 27);
        if (!first) { return first; }
        auto second = story(5, 28);
        if (!second) { return second; }
        enter();
        return Result<bool>::success(true);
    }

    // 62CD0 从第 52 关的抉择选择旁白；角色静画沿用同一条 STORY.BIN 记录。
    variant_ = events_.flags[18 - 1] != 0;
    if (variant_)
    {
        auto first = story(6, 29, 18);
        if (!first) { return first; }
    }
    const unsigned id = variant_ ? 3 : 2;
    auto opening = story(id, variant_ ? 30 : 31, variant_ ? 0 : 22);
    if (!opening) { return opening; }
    auto range = record(id);
    if (!range) { return Result<bool>::failure(range.error()); }
    const auto [offset, size] = range.value();
    const size_t entry = 2 + size_t(id - 1) * 12;
    const size_t cast_offset = directory.number(entry + 8), cast_count = directory.number(entry + 10);
    if (cast_offset >= size || cast_count < 10 || cast_count > (size - cast_offset) / 20)
    {
        return Result<bool>::failure(make_error("Invalid S1 ending cast directory"));
    }
    const size_t cast = offset + cast_offset, narration = cast + cast_count * 20;
    // 62EA9 只为前九张查找友军角色；第十张总是保留原画且不叠加文字。
    for (unsigned index = 0; index < 10; ++index)
    {
        StoryPage phase{ .image = index + 1, .record = id, .cast = true };
        if (index < 9)
        {
            const size_t row = cast + index * 20;
            const unsigned role = directory.number(row);
            const auto unit = std::find_if(events_.units.begin(), events_.units.end(), [&](const Events::Unit& current)
                {
                    return current.id == role && !current.hostile();
                });
            if (unit == events_.units.end()) { continue; }
            const size_t position = directory.number(row + 14, 4), length = directory.number(row + 18);
            if (position > offset + size - narration || length > offset + size - narration - position
                || !copy_text(narration + position, narration + position + length, phase.body) || !copy_text(row + 2, row + 14, phase.name))
            {
                return Result<bool>::failure(make_error("Invalid S1 ending cast text"));
            }
            phase.role = role;
            phase.kills = unit->ending_kills;
            phase.losses = unit->ending_losses;
        }
        auto card = append(std::move(phase));
        if (!card) { return card; }
    }
    enter();
    return Result<bool>::success(true);
}

auto Ending::try_class_image_validated(std::vector<uint8_t>& image, unsigned appearance) const -> s2ne::Result<bool>
{
    auto group = [&](unsigned id)
    {
        return size_t(dword(pal_, 808 + 8 * (64 + id - 1)) - 10 - (id - 1));
    };
    size_t index = group(1), frames = group(2);
    if (!appearance || appearance > word(prg_, index))
    {
        return s2ne::Result<bool>::failure(make_error("Invalid ending class appearance"));
    }
    unsigned first = word(prg_, index + 2 + (appearance - 1) * 8 + 2);
    size_t table = frames + 2 + first * 7;
    size_t p = frames + dword(prg_, table), end = p + word(prg_, table + 4);
    unsigned w = word(prg_, p) + 1, h = word(prg_, p + 2) + 1;
    p += 4;
    size_t n = 0;
    while (p < end)
    {
        unsigned op = prg_.at(p++), count = op ? op & 127 : 1, c = 0;
        if (op && !(op & 128))
        {
            c = prg_.at(p++);
        }
        while (count--)
        {
            unsigned ink = op & 128 ? prg_.at(p++) : c;
            if (n >= size_t(w) * h)
            {
                return s2ne::Result<bool>::failure(make_error("Invalid ending class image"));
            }
            int x = 225 - int(w / 2) + int(n % w), y = 180 - int(h) + int(n / w);
            ++n;
            if (ink && x >= 0 && x < 640 && y >= 0 && y < 480)
            {
                size_t q = (size_t(y) * 640 + x) * 4;
                for (unsigned k = 0; k < 3; ++k)
                {
                    image[q + k] = uint8_t(unsigned(pal_.at(ink * 3 + k)) * 255 / 63);
                }
                image[q + 3] = 255;
            }
        }
    }
    if (n != size_t(w) * h)
    {
        return s2ne::Result<bool>::failure(make_error("Truncated ending class image"));
    }

    return s2ne::Result<bool>::success(true);
}

auto Ending::try_class_image(std::vector<uint8_t>& image, unsigned appearance) const -> s2ne::Result<bool>
{
    auto output = image;
    auto result = try_class_image_validated(output, appearance);
    if (result)
    {
        image.swap(output);
    }
    return result;
}

auto Ending::class_image(std::vector<uint8_t>& image, unsigned appearance) const -> void
{
    auto result = try_class_image(image, appearance);
    if (!result)
    {
        report_error(result.error());
    }
}

auto Ending::enter_music() -> void
{
    if (events_.s1_rules)
    {
        if (done() || !music_audio_) { return; }
        const auto& page = sequence_[page_];
        const unsigned track = page.movie ? 0 : story_pages_[page.illustration].music;
        if (track || page.movie)
        {
            auto played = music_audio_(track);
            if (!played) { report_error(played.error()); }
        }
        return;
    }
    if (done() || !midi_audio_) { return; }
    const auto& page = sequence_[page_];
    unsigned id = 0;
    // 原41F5DD在整段角色／插画序列前只播一次20，随后41EDD4统计页切13。
    if (!role_music_started_ && (page.role >= 0 || page.illustration >= 0)) { id = events_.dr_rules ? 11 : 20; }
    else if (page.summary) { id = events_.dr_rules ? 22 : 13; }
    if (id)
    {
        auto played = midi_audio_(id);
        if (!played) { report_error(played.error()); }
        else if (!page.summary) { role_music_started_ = true; }
    }
}

auto Ending::enter() -> void
{
    if (movie_audio_ && stop_audio_)
    {
        auto stopped = movie_audio_->finish(stop_audio_);
        if (!stopped) { report_error(stopped.error()); }
    }
    elapsed_ = 0;
    movie_.reset();
    movie_frames_ = 0;
    movie_image_.clear();
    if (done())
    {
        return;
    }
    const auto& p = sequence_[page_];
    enter_music();
    if (p.illustration >= 0)
    {
        scroll_ = unsigned(illustrations_.at(p.illustration).size() / (640 * 4)) - 480;
    }
    if (p.movie)
    {
        if (events_.s1_rules)
        {
            movie_ = std::move(s1_movie_);
            s1_movie_.reset();
            movie_->double_pixels = true;
        }
        else if (events_.dr_rules)
        {
            movie_.emplace(root_ / "texture" / "ending" / ("movie-" + std::to_string(p.movie) + ".flc"));
            if (music_audio_)
            {
                auto stopped = music_audio_(0);
                if (!stopped) { report_error(stopped.error()); }
            }
        }
        else
        {
            movie_.emplace(Flic::from_disc(root_, 20 + p.movie, disc_));
            movie_->delay = std::max(10u, (movie_->delay * 10 / 48) * 10);
            if (movie_audio_)
            {
                auto begun = movie_audio_->begin(p.movie, 0);
                if (!begun) { report_error(begun.error()); }
            }
        }
    }
}

auto Ending::scrolling() const -> bool { return std::find(illustration_pages_.begin(), illustration_pages_.end(), unsigned(page_)) != illustration_pages_.end(); }

auto Ending::string(size_t p) const -> std::vector<uint8_t>
{
    std::vector<uint8_t> result;
    while (text_.at(p))
    {
        result.push_back(text_.at(p++));
    }
    return result;
}

auto Ending::try_pcx(const std::filesystem::path& root, unsigned id, Disc disc) -> s2ne::Result<std::vector<uint8_t>>
{
    auto loaded = DiscResources(root).try_dat_entry(disc, id);
    if (!loaded) { return s2ne::Result<std::vector<uint8_t>>::failure(loaded.error()); }
    auto b = std::move(loaded).value();
    if (b.size() < 897 || b[0] != 10 || b[2] != 1 || b[3] != 8 || b[65] != 1 || word(b, 8) != 639 || word(b, 10) < 479)
    {
        return s2ne::Result<std::vector<uint8_t>>::failure(make_error("Unsupported native ending PCX"));
    }
    size_t colors = b.size() - 768;
    if (b.at(colors - 1) != 12)
    {
        return s2ne::Result<std::vector<uint8_t>>::failure(make_error("Missing ending palette"));
    }
    unsigned stride = word(b, 66), height = word(b, 10) + 1;
    if (stride < 640)
    {
        return s2ne::Result<std::vector<uint8_t>>::failure(make_error("Invalid ending PCX stride"));
    }
    auto image = texture_resources.load_image_scaled("ending", id, 640, int(height));
    if (!image) { return s2ne::Result<std::vector<uint8_t>>::failure(image.error()); }
    return s2ne::Result<std::vector<uint8_t>>::success(std::move(image).value().pixels);
}

auto Ending::pcx(const std::filesystem::path& root, unsigned id, Disc disc) -> std::vector<uint8_t>
{
    auto result = try_pcx(root, id, disc);
    return std::move(result).value();
}

auto Ending::paragraph(std::vector<uint8_t>& image, const std::vector<uint8_t>& bytes, int x, int y, int width) const -> s2ne::Result<bool>
{
    return font_.try_draw_original_wrapped(image, bytes, x, y, 175, 20, unsigned(width / 28), 28);
}

auto Ending::role_text(std::vector<uint8_t>& image, const std::vector<uint8_t>& text) const -> s2ne::Result<bool>
{
    size_t p = 0;
    for (unsigned row = 0; row < 30 && p < text.size(); ++row)
    {
        int compensation = 0;
        for (unsigned cell = 0, units = 1; units < 50 && p < text.size(); ++cell)
        {
            unsigned c = text[p++];
            if (!c || c == 10)
            {
                return s2ne::Result<bool>::success(true);
            }
            if (c == '*')
            {
                if (!cell)
                {
                    --cell;
                }
                else
                {
                    break;
                }
                continue;
            }
            std::vector<uint8_t> glyph{ uint8_t(std::max(c, 30u)) };
            if (c > 128)
            {
                if (p >= text.size()) { return s2ne::Result<bool>::failure(make_error("Truncated ending role text")); }
                glyph.push_back(text.at(p++));
                units += 2;
            }
            else
            {
                ++units;
            }
            const int x = (events_.dr_rules ? 34 : 120) + int(cell) * 16 - compensation;
            const int y = (events_.dr_rules ? 247 : 230) + int(row) * 20;
            auto drawn = font_.try_draw_small(image, glyph, x, y, 175, true);
            if (!drawn) { return drawn; }
            if (c <= 128)
            {
                compensation += 8;
            }
        }
    }
    return s2ne::Result<bool>::success(true);
}

Ending::Ending(Menu font, const std::filesystem::path& root, const Events& events, Disc disc) : font_(std::move(font)), events_(events), root_(root), disc_((events.stage == 61 || events.stage == 130 || events.stage == 131) ? Disc::two : disc) {}

auto Ending::initialize(const std::filesystem::path& root, const Events& events, Disc disc) -> s2ne::Result<bool>
{
    if (events.s1_rules) { return initialize_story(); }
    disc = disc_;
    // 原40DDD5/40D6D6按后续关号为0进入41E9CF；结局入口不按关号或旗标白名单授权。
    auto campaign = Campaign::create(root);
    if (!campaign) { return s2ne::Result<bool>::failure(campaign.error()); }
    Events source = events;
    auto stage_loaded = source.try_load_stage(events.stage);
    if (!stage_loaded) { return s2ne::Result<bool>::failure(stage_loaded.error()); }
    auto route = Campaign::try_completed_story_route(source, events);
    if (!route) { return s2ne::Result<bool>::failure(route.error()); }
    auto stage = campaign.value().try_stage(events.stage);
    if (!stage) { return s2ne::Result<bool>::failure(stage.error()); }
    unsigned selected = route.value() ? route.value() : stage.value().next;
    if (events.script_route && *events.script_route > 0) { selected = unsigned(*events.script_route); }
    if (selected != 0)
    {
        return s2ne::Result<bool>::failure(make_error("Native terminal outcome not authorized"));
    }
    auto pal_read_result = read_shared_resource(root / "SUPERSP.PAL");
    if (!pal_read_result)
    {
        return s2ne::Result<bool>::failure(pal_read_result.error());
    }
    pal_ = std::move(pal_read_result).value();
    auto cel_read_result = read_shared_resource(root / "SUPERSP.CEL");
    if (!cel_read_result)
    {
        return s2ne::Result<bool>::failure(cel_read_result.error());
    }
    cel_ = std::move(cel_read_result).value();
    auto prg_read_result = read_shared_resource(root / "SUPERSP.PRG");
    if (!prg_read_result)
    {
        return s2ne::Result<bool>::failure(prg_read_result.error());
    }
    prg_ = std::move(prg_read_result).value();
    const auto ending_dir = root / "texture" / "ending";
    unsigned dr_epilogue_movie = 0;
    if (events.dr_rules)
    {
        auto story = read_resource(ending_dir / "story.bin");
        if (!story) { return Result<bool>::failure(story.error()); }
        text_ = std::move(story).value();
        // 原6BEBE以全局旗标53、52、54、51的顺序选择后日谈。
        variant_ = 4;
        for (const auto& [flag, variant, movie] : std::array<std::array<unsigned, 3>, 4>{ { { 53, 2, 12 }, { 52, 1, 14 }, { 54, 3, 11 }, { 51, 0, 13 } } })
        {
            if (!events.flags[flag - 1]) { continue; }
            variant_ = variant;
            dr_epilogue_movie = movie;
            break;
        }
    }
    else
    {
        auto bin_result = read_shared_resource(root / "SUPERSP.BIN");
        if (!bin_result)
        {
            return s2ne::Result<bool>::failure(bin_result.error());
        }
        auto bin = std::move(bin_result).value();
        size_t at = 848 + 16;
        ResourceReader palette(pal_);
        const unsigned raw_offset = palette.number(at, 4), raw_size = palette.number(at + 4, 4);
        if (!palette || raw_offset < 13 || raw_size < 13) { return s2ne::Result<bool>::failure(make_error("Invalid BIN3 ending directory")); }
        size_t offset = raw_offset - 13, size = raw_size - 13;
        if (offset > bin.size() || size > bin.size() - offset)
        {
            return s2ne::Result<bool>::failure(make_error("Invalid BIN3 ending text"));
        }
        text_.assign(bin.begin() + offset, bin.begin() + offset + size);
        for (unsigned i = 0; i < 8; ++i)
        {
            if (events.flags[71 + i])
            {
                variant_ = i;
                break;
            }
        }
    }
    std::vector<unsigned> order{ 11, 1, 22, 2, 3, 4, 14, 15, 18, 32, 16, 17, 42 };
    std::vector<std::pair<unsigned, unsigned>> role_images;
    const auto role_manifest = ending_dir / "roles.json";
    if (events.dr_rules)
    {
        std::ifstream input(role_manifest);
        const auto records = nlohmann::json::parse(input, nullptr, false);
        if (!records.is_array() || records.empty()) { return Result<bool>::failure(make_error("Invalid ending role illustration directory")); }
        order.clear();
        for (const auto& record : records)
        {
            if (!record.is_object() || !record.contains("role") || !record["role"].is_number_unsigned()
                || !record.contains("image") || !record["image"].is_number_unsigned()
                || !record.contains("height") || !record["height"].is_number_unsigned())
            {
                return Result<bool>::failure(make_error("Invalid ending role illustration record"));
            }
            const unsigned role = record["role"].get<unsigned>(), id = record["image"].get<unsigned>(), height = record["height"].get<unsigned>();
            if (!role || role > 40 || !id || height < 480 || height > 8192 || std::find(order.begin(), order.end(), role) != order.end())
            {
                return Result<bool>::failure(make_error("Invalid ending role illustration values"));
            }
            order.push_back(role);
            role_images.emplace_back(id, height);
        }
    }
    auto append = [&](unsigned id)
    {
        if (std::any_of(events.units.begin(), events.units.end(), [&](auto& u)
                {
                    return u.id == id && !u.hostile() && (!events.dr_rules || !(u.status_flags & 0x60));
                }))
        {
            roles_.push_back(id);
        }
    };
    for (auto id : order)
    {
        append(id);
    }
    const unsigned last_role = events.dr_rules ? 27 : 36;
    for (unsigned id = 1; id <= last_role; ++id)
    {
        if (std::find(order.begin(), order.end(), id) == order.end())
        {
            append(id);
        }
    }
    if (events.dr_rules)
    {
        auto image = texture_resources.load_image("ending", 121);
        if (!image) { return Result<bool>::failure(image.error()); }
        if (image.value().width != 640 || image.value().height != 480) { return Result<bool>::failure(make_error("Invalid DR ending background dimensions")); }
        background_ = std::move(image).value().pixels;
    }
    else
    {
        auto background_result = try_pcx(root, 26, disc);
        if (!background_result) { return Result<bool>::failure(background_result.error()); }
        background_ = std::move(background_result).value();
    }
    if (!events.dr_rules)
    {
        auto intro_result = try_pcx(root, 40, disc);
        if (!intro_result)
        {
            return s2ne::Result<bool>::failure(intro_result.error());
        }
        intro_ = std::move(intro_result).value();
        sequence_.push_back(Page{ .text = 0 });
        sequence_.push_back(Page{ .movie = 4 });
        sequence_.push_back(Page{ .text = 1 });
        sequence_.push_back(Page{ .movie = 5 });
    }
    else
    {
        sequence_.push_back(Page{ .movie = 15 });
    }
    for (size_t r = 0; r < roles_.size(); ++r)
    {
        auto it = std::find(order.begin(), order.end(), roles_[r]);
        if (it != order.end())
        {
            illustration_pages_.push_back(unsigned(sequence_.size()));
            const auto index = size_t(it - order.begin());
            auto illustration = Result<std::vector<uint8_t>>::success({});
            if (!role_images.empty())
            {
                auto loaded = texture_resources.load_image("ending", role_images[index].first);
                if (!loaded) { return Result<bool>::failure(loaded.error()); }
                if (loaded.value().width != 640 || loaded.value().height != int(role_images[index].second)) { return Result<bool>::failure(make_error("Invalid DR ending illustration dimensions")); }
                illustration = Result<std::vector<uint8_t>>::success(std::move(loaded).value().pixels);
            }
            else
            {
                illustration = try_pcx(root, 27 + unsigned(index), disc);
            }
            if (!illustration)
            {
                return s2ne::Result<bool>::failure(illustration.error());
            }
            illustrations_.push_back(std::move(illustration).value());
            sequence_.push_back(Page{ .illustration = int(illustrations_.size() - 1) });
        }
        sequence_.push_back(Page{ .role = int(r) });
        if (!events.dr_rules) { sequence_.push_back(Page{ .role = int(r), .relationship = true }); }
    }
    if (events.dr_rules)
    {
        if (dr_epilogue_movie) { sequence_.push_back(Page{ .movie = dr_epilogue_movie }); }
        else
        {
            sequence_.push_back(Page{ .text = 8 });
        }
        sequence_.push_back(Page{ .summary = true });
        sequence_.push_back(Page{ .text = 9 });
    }
    else
    {
        sequence_.push_back(Page{ .summary = true });
        sequence_.push_back(Page{ .text = 2 });
        sequence_.push_back(Page{ .movie = 3 });
    }
    enter();

    return s2ne::Result<bool>::success(true);
}

Ending::Ending(const std::filesystem::path& root, const Events& events, Disc disc) : Ending(std::move(*create(root, events, disc).value()))
{
}

auto Ending::create(const std::filesystem::path& root, const Events& events, Disc disc) -> s2ne::Result<std::unique_ptr<Ending>>
{
    auto font = Menu::create(root);
    if (!font) { return s2ne::Result<std::unique_ptr<Ending>>::failure(font.error()); }
    auto result = std::unique_ptr<Ending>(new Ending(std::move(font).value(), root, events, disc));
    auto ready = result->initialize(root, events, disc);
    if (!ready)
    {
        return s2ne::Result<std::unique_ptr<Ending>>::failure(ready.error());
    }
    return s2ne::Result<std::unique_ptr<Ending>>::success(std::move(result));
}

auto Ending::page() const -> size_t { return page_; }

auto Ending::pages() const -> size_t { return sequence_.size(); }

auto Ending::variant() const -> unsigned { return variant_; }

auto Ending::done() const -> bool { return page_ >= pages(); }

auto Ending::automatic() const -> bool
{
    if (done()) { return false; }
    if (movie_) { return true; }
    if (events_.s1_rules) { return story_pages_[sequence_[page_].illustration].cast; }
    return scrolling();
}

auto Ending::movie_frames() const -> unsigned { return movie_frames_; }

auto Ending::set_effect_audio(const std::filesystem::path& root, AniAudio::Play play, AniAudio::Stop stop) -> void
{
    if (events_.dr_rules || events_.s1_rules) { return; }
    if (movie_audio_) { return; }
    auto loaded = AniAudio::create(root);
    if (!loaded)
    {
        report_error(loaded.error());
        return;
    }
    movie_audio_ = std::move(loaded).value();
    movie_audio_->play_music = music_audio_;
    movie_audio_->play_midi = midi_audio_;
    play_audio_ = std::move(play);
    stop_audio_ = std::move(stop);
    if (movie_)
    {
        auto begun = movie_audio_->begin(sequence_[page_].movie, 0);
        if (!begun) { report_error(begun.error()); }
    }
}

auto Ending::set_music_audio(AniAudio::Music play, AniAudio::Music midi) -> void
{
    bool initial = !music_audio_;
    music_audio_ = std::move(play);
    midi_audio_ = std::move(midi);
    if (movie_audio_)
    {
        movie_audio_->play_music = music_audio_;
        movie_audio_->play_midi = midi_audio_;
    }
    if (initial) { enter_music(); }
}

auto Ending::phase_description() const -> std::string
{
    if (done())
    {
        return "returned";
    }
    const auto& p = sequence_[page_];
    if (p.movie)
    {
        return "movie" + std::to_string(p.movie) + " frame=" + std::to_string(movie_frames_) + " frames=" + std::to_string(movie_ ? movie_->frames : 0) + " delay=" + std::to_string(movie_ ? movie_->delay : 0);
    }
    if (events_.s1_rules)
    {
        const auto& story = story_pages_[p.illustration];
        if (story.cast) { return "S1 ending cast=" + std::to_string(story.image) + " role=" + std::to_string(story.role); }
        return "S1 ending still=" + std::to_string(story.image) + " text=" + std::to_string(story.record);
    }
    if (p.illustration >= 0)
    {
        return "41F011 scroll remaining=" + std::to_string(scroll_) + " rows=" + std::to_string(illustrations_[p.illustration].size() / (640 * 4)) + " step=3/10ms";
    }
    if (p.summary)
    {
        return "41EDD4 campaign statistics";
    }
    if (p.role >= 0)
    {
        return "41F167 role=" + std::to_string(roles_[p.role]) + (p.relationship ? " relationships" : " class/stat/text");
    }
    return std::string(events_.dr_rules ? "DR ending text=" : "BIN3 text=") + std::to_string(p.text);
}

auto Ending::tick(unsigned milliseconds) -> void
{
    if (events_.s1_rules && !done() && !movie_ && story_pages_[sequence_[page_].illustration].cast)
    {
        elapsed_ += milliseconds;
        const unsigned height = unsigned(illustrations_[sequence_[page_].illustration].size() / (640 * 4)) - 480;
        scroll_ = height - std::min(height, elapsed_ / 40 * 12 / 5);
        if (elapsed_ >= 279 * 40 + 1000)
        {
            ++page_;
            enter();
        }
        return;
    }
    if (!automatic())
    {
        return;
    }
    elapsed_ += milliseconds;
    if (movie_)
    {
        if (elapsed_ >= movie_->delay)
        {
            elapsed_ = 0;
            if (!movie_->next(movie_image_))
            {
                ++page_;
                enter();
                return;
            }
            ++movie_frames_;
            if (movie_audio_ && play_audio_ && stop_audio_)
            {
                auto played = movie_audio_->advance(movie_frames_, play_audio_, stop_audio_);
                if (!played) { report_error(played.error()); }
            }
        }
    }
    else
    {
        while (scroll_ && elapsed_ >= 10)
        {
            elapsed_ -= 10;
            scroll_ = scroll_ > 3 ? scroll_ - 3 : 0;
        }
        if (!scroll_ && elapsed_ >= 500)
        {
            ++page_;
            enter();
        }
    }
}

auto Ending::advance() -> void
{
    if (!done() && (!automatic() || (events_.s1_rules && !movie_)))
    {
        ++page_;
        enter();
    }
}

auto Ending::skip_movie() -> bool
{
    if (!movie_) { return false; }
    ++page_;
    enter();
    return true;
}

auto Ending::draw_story_text(std::vector<uint8_t>& image, const std::vector<uint8_t>& text, int x, int y, unsigned columns) const -> Result<bool>
{
    std::vector<uint8_t> line;
    unsigned units = 1;
    const auto draw_line = [&]() -> Result<bool>
    {
        auto drawn = font_.try_draw_small(image, line, x, y, 239);
        line.clear();
        units = 1;
        y += 38;
        return drawn;
    };
    for (size_t i = 0; i < text.size() && y < 480;)
    {
        const auto lead = text[i++];
        if (lead == '\n') { break; }
        if (lead != '*')
        {
            line.push_back(lead);
            ++units;
            if (lead > 128)
            {
                if (i == text.size()) { return Result<bool>::failure(make_error("Truncated S1 ending Big5 text")); }
                line.push_back(text[i++]);
                ++units;
            }
        }
        if (lead == '*' || units >= columns * 2)
        {
            auto drawn = draw_line();
            if (!drawn) { return drawn; }
        }
    }
    if (!line.empty() && y < 480) { return draw_line(); }
    return Result<bool>::success(true);
}

auto Ending::draw_story() const -> Result<std::vector<uint8_t>>
{
    const auto& phase = sequence_[page_];
    const auto& story = story_pages_[phase.illustration];
    const auto& source = illustrations_[phase.illustration];
    const auto first = source.begin() + size_t(story.cast ? scroll_ : 0) * 640 * 4;
    std::vector<uint8_t> image(first, first + 640 * 480 * 4);
    if (!story.cast)
    {
        auto drawn = draw_story_text(image, story.body, 196, 298, 16);
        if (!drawn) { return Result<std::vector<uint8_t>>::failure(drawn.error()); }
    }
    else if (story.role && !scroll_)
    {
        auto name = story.name;
        name.insert(name.begin(), '"');
        name.push_back('"');
        const auto stat = [&](std::vector<uint8_t> label, unsigned value, int x) -> Result<bool>
        {
            const auto number = std::to_string(value);
            label.insert(label.end(), number.begin(), number.end());
            return font_.try_draw_small(image, label, x, 432, 246);
        };
        auto drawn = font_.try_draw_small(image, name, 64, 432, 246);
        if (drawn) { drawn = stat({ 0xbe, 0xd4, 0xb3, 0xd3, ':' }, story.kills, 260); }
        if (drawn) { drawn = stat({ 0xbe, 0xd4, 0xb1, 0xd1, ':' }, story.losses, 440); }
        if (drawn) { drawn = draw_story_text(image, story.body, 2, 318, 40); }
        if (!drawn) { return Result<std::vector<uint8_t>>::failure(drawn.error()); }
    }
    return Result<std::vector<uint8_t>>::success(std::move(image));
}

auto Ending::try_draw() const -> s2ne::Result<std::vector<uint8_t>>
{
    auto image = background_;
    if (done())
    {
        return s2ne::Result<std::vector<uint8_t>>::success(image);
    }
    const auto& phase = sequence_[page_];
    if (phase.movie)
    {
        return s2ne::Result<std::vector<uint8_t>>::success(movie_image_.empty() ? std::vector<uint8_t>(640 * 480 * 4) : movie_image_);
    }
    if (events_.s1_rules) { return draw_story(); }
    if (phase.illustration >= 0)
    {
        const auto& source = illustrations_[phase.illustration];
        std::copy_n(source.begin() + size_t(scroll_) * 640 * 4, image.size(), image.begin());
        return s2ne::Result<std::vector<uint8_t>>::success(image);
    }
    unsigned count = word(text_, 0);
    size_t records = 4, variants = records + count * 6;
    if (phase.role < 0 && !phase.summary)
    {
        if (events_.dr_rules)
        {
            const auto bytes = string(dword(text_, records + phase.text * 6));
            auto drawn = font_.try_draw_original_wrapped(image, bytes, phase.text == 9 ? 100 : 37, 50, 175, 20, 25, 20);
            if (!drawn) { return Result<std::vector<uint8_t>>::failure(drawn.error()); }
            return Result<std::vector<uint8_t>>::success(std::move(image));
        }
        image = phase.text < 2 ? intro_ : background_;
        auto text = paragraph(image, string(dword(text_, records + phase.text * 6)), phase.text < 2 ? 25 : 60, phase.text == 1 ? 120 : 50, 590);
        if (!text) { return s2ne::Result<std::vector<uint8_t>>::failure(text.error()); }
        return s2ne::Result<std::vector<uint8_t>>::success(image);
    }
    if (phase.summary)
    {
        if (!events_.ending_statistics)
        {
            return s2ne::Result<std::vector<uint8_t>>::failure(make_error("Native ending campaign statistics unavailable"));
        }
        unsigned total = 0;
        for (auto id : roles_)
        {
            auto it = std::find_if(events_.units.begin(), events_.units.end(), [&](const auto& u)
                {
                    return !u.hostile() && u.id == id;
                });
            total += it->ending_kills;
        }
        if (events_.dr_rules)
        {
            const auto& statistics = *events_.ending_statistics;
            const std::array values{ statistics[0], statistics[1], int(total) };
            const std::array labels{ "總共進行關數", "難度", "殺敵總數" };
            for (size_t i = 0; i < labels.size(); ++i)
            {
                const int y = 50 + int(i) * 28;
                std::vector<uint8_t> label;
                if (!utf8_to_big5(labels[i], label)) { return Result<std::vector<uint8_t>>::failure(make_error("Invalid DR ending statistic label")); }
                auto caption = font_.try_draw_original_large(image, label, 70, y, 175);
                if (!caption) { return Result<std::vector<uint8_t>>::failure(caption.error()); }
                const auto number = std::to_string(values[i]);
                auto drawn = font_.try_draw_original_large(image, { number.begin(), number.end() }, 400, y, 175);
                if (!drawn) { return Result<std::vector<uint8_t>>::failure(drawn.error()); }
            }
            return Result<std::vector<uint8_t>>::success(std::move(image));
        }
        auto text = paragraph(image, font_.text_bytes(258), 70, 50, 300);
        if (!text) { return s2ne::Result<std::vector<uint8_t>>::failure(text.error()); }
        const std::array<int, 6> y{ 50, 78, 106, 130, 158, 186 };
        for (size_t i = 0; i < 6; ++i)
        {
            auto number = std::to_string(i < 5 ? (*events_.ending_statistics)[i] : int(total));
            auto drawn = font_.try_draw_original_large(image, { number.begin(), number.end() }, 400, y[i], 175);
            if (!drawn) { return s2ne::Result<std::vector<uint8_t>>::failure(drawn.error()); }
        }
        return s2ne::Result<std::vector<uint8_t>>::success(image);
    }
    auto id = roles_.at(phase.role);
    const auto& unit = *std::find_if(events_.units.begin(), events_.units.end(), [&](auto& u)
        {
            return u.id == id && !u.hostile();
        });
    if (!phase.relationship)
    {
        auto class_result = try_class_image(image, unit.appearance);
        if (!class_result)
        {
            return s2ne::Result<std::vector<uint8_t>>::failure(class_result.error());
        }
        auto name = font_.try_draw_original_large(image, unit.name, 367, 42, 175);
        if (!name) { return s2ne::Result<std::vector<uint8_t>>::failure(name.error()); }
        auto title = unit.profession;
        auto level = " " + std::to_string(unit.level) + " ";
        title.insert(title.end(), level.begin(), level.end());
        auto suffix = font_.text_bytes(113);
        title.insert(title.end(), suffix.begin(), suffix.end());
        auto heading = font_.try_draw_original_large(image, title, 367, 72, 175);
        if (!heading) { return s2ne::Result<std::vector<uint8_t>>::failure(heading.error()); }
        auto number = [&](unsigned label, int value, int y)
        {
            auto text = font_.text_bytes(label);
            auto n = std::to_string(value);
            text.insert(text.end(), n.begin(), n.end());
            return font_.try_draw_original_large(image, text, 367, y, 175);
        };
        if (!unit.ending_combat_value && !events_.dr_rules)
        {
            return s2ne::Result<std::vector<uint8_t>>::failure(make_error("Native ending cached combat statistic unavailable"));
        }
        const int combat_value = unit.ending_combat_value.value_or(unit.hp);
        auto combat = number(28, combat_value, 102);
        if (!combat) { return s2ne::Result<std::vector<uint8_t>>::failure(combat.error()); }
        auto kills = number(256, int(unit.ending_kills), 132);
        if (!kills) { return s2ne::Result<std::vector<uint8_t>>::failure(kills.error()); }
        auto losses = number(257, int(unit.ending_losses), 162);
        if (!losses) { return s2ne::Result<std::vector<uint8_t>>::failure(losses.error()); }
        size_t list = dword(text_, variants + variant_ * 8);
        unsigned n = word(text_, variants + variant_ * 8 + 4);
        for (unsigned i = 0; i < n; ++i)
        {
            size_t p = list + i * 8;
            if (word(text_, p) == id)
            {
                auto text = role_text(image, string(dword(text_, p + 2)));
                if (!text) { return s2ne::Result<std::vector<uint8_t>>::failure(text.error()); }
                break;
            }
        }
        if (unit.portrait)
        {
            auto portraits = texture_resources.group_available("portraits");
            if (!portraits) { return Result<std::vector<uint8_t>>::failure(portraits.error()); }
            if (portraits.value())
            {
                auto drawn = texture_resources.draw_group(image, "portraits", 2 * (unit.portrait - 1), 53, 76, {}, nullptr);
                if (!drawn) { return Result<std::vector<uint8_t>>::failure(drawn.error()); }
                return Result<std::vector<uint8_t>>::success(std::move(image));
            }
            size_t g = dword(pal_, 824) - 58, p = g + dword(cel_, g + 2 + (unit.portrait * 2 - 2) * 8);
            unsigned type = cel_.at(p++), w = word(cel_, p) + 1, h = word(cel_, p + 2) + 1;
            p += 4;
            for (unsigned y = 0; y < h; ++y)
            {
                for (unsigned x = 0; x < w;)
                {
                    unsigned op = type ? 0x81 : cel_.at(p++), n = op ? op & 127 : 1, c = 0;
                    if (!n || n > w - x)
                    {
                        return s2ne::Result<std::vector<uint8_t>>::failure(make_error("Invalid ending portrait"));
                    }
                    if (op && !(op & 128))
                    {
                        c = cel_.at(p++);
                    }
                    while (n--)
                    {
                        unsigned ink = op & 128 ? cel_.at(p++) : c;
                        int dx = 53 + int(x++), dy = 76 + int(y);
                        if (ink && dx >= 0 && dy >= 0 && dx < 640 && dy < 480)
                        {
                            size_t q = (size_t(dy) * 640 + dx) * 4;
                            for (unsigned k = 0; k < 3; ++k)
                            {
                                image[q + k] = uint8_t(unsigned(pal_.at(ink * 3 + k)) * 255 / 63);
                            }
                        }
                    }
                }
            }
        }
    }
    else
    {
        auto title = unit.name;
        title.push_back(' ');
        auto label = font_.text_bytes(261);
        title.insert(title.end(), label.begin(), label.end());
        auto heading = font_.try_draw_original_large(image, title, 34, 220, 175);
        if (!heading) { return s2ne::Result<std::vector<uint8_t>>::failure(heading.error()); }
        unsigned row = 0;
        for (const auto& other : events_.units)
        {
            if (other.hostile() || other.id == id || other.id < 1 || other.id > 40)
            {
                continue;
            }
            int x = row % 2 ? 320 : 34, y = 250 + int(row / 2) * 26;
            auto name = other.name;
            std::string value = ":" + std::to_string(unit.relationships[other.id - 1]);
            name.insert(name.end(), value.begin(), value.end());
            auto drawn = font_.try_draw_original_large(image, name, x, y, 175);
            if (!drawn) { return s2ne::Result<std::vector<uint8_t>>::failure(drawn.error()); }
            if (++row >= 16)
            {
                break;
            }
        }
    }
    return s2ne::Result<std::vector<uint8_t>>::success(image);
}

auto Ending::draw() const -> std::vector<uint8_t>
{
    auto result = try_draw();
    return std::move(result).value();
}
}    //namespace s2ne
