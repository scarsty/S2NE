#include "spell_visual.h"
#include "spell_resource.h"

namespace s2ne
{
auto SpellVisual::create_scripted(const std::filesystem::path& root, unsigned id) -> Result<SpellVisual>
{
    auto loaded = read_shared_resource(root / "SCRIPT_EFFECTS.BIN");
    if (!loaded) { return Result<SpellVisual>::failure(loaded.error()); }
    ResourceReader archive(loaded.value());
    const unsigned count = archive.number(0);
    if (!id || id > count || !archive.extent(2, size_t(count) * 8))
    {
        return Result<SpellVisual>::failure(make_error("Invalid scripted visual directory"));
    }
    const size_t offset = archive.number(2 + (id - 1) * 8, 4), length = archive.number(6 + (id - 1) * 8, 4);
    if (length < 20 || offset < 2 + count * 8 || !archive.extent(offset, length))
    {
        return Result<SpellVisual>::failure(make_error("Invalid scripted visual extent"));
    }
    const auto entry = std::span<const uint8_t>(loaded.value()).subspan(offset + 4, length - 4);
    ResourceReader reader(entry);
    std::array<unsigned, 8> header{};
    for (unsigned i = 0; i < 8; ++i) { header[i] = reader.number(i * 2); }
    const int order = int16_t(header[6]);
    const size_t orders = order > 0 ? size_t(order) : 0;
    const size_t directory = 16 + header[5] * 2 + orders, data = directory + header[0] * 8;
    if (!header[0] || header[0] > 4096 || !header[3] || header[3] > 640 || !header[4] || header[4] > 480
        || header[5] > 256 || !header[7] || !reader.extent(16, data - 16)
        || loaded.value()[offset + 1] > 100)
    {
        return Result<SpellVisual>::failure(make_error("Invalid scripted visual header"));
    }
    SpellVisual result;
    result.amounts_.fill(-1);
    result.tint_source_ = loaded.value()[offset];
    result.tint_amount_ = loaded.value()[offset + 1];
    result.anchor_x_ = int16_t(header[1]);
    result.anchor_y_ = int16_t(header[2]);
    if (!result.anchor_x_ && !result.anchor_y_)
    {
        result.anchor_x_ = int(header[3] / 2);
        result.anchor_y_ = int(header[4]);
    }
    result.frame_delay_ = header[7] * 10;
    for (unsigned i = 0; i < header[5]; ++i)
    {
        const unsigned amount = entry[16 + header[5] + i];
        if (amount > 100) { return Result<SpellVisual>::failure(make_error("Invalid scripted visual blend")); }
        result.amounts_[entry[16 + i]] = int(amount);
    }
    std::vector<Skill32Visual::Frame> frames;
    for (unsigned i = 0; i < header[0]; ++i)
    {
        const size_t start = reader.number(directory + i * 8, 4), size = reader.number(directory + i * 8 + 4, 4);
        if (!reader || start > entry.size() - data || size > entry.size() - data - start)
        {
            return Result<SpellVisual>::failure(make_error("Invalid scripted visual frame extent"));
        }
        auto decoded = Skill32Visual::try_decode({ entry.begin() + data + start, entry.begin() + data + start + size }, header[3], header[4]);
        if (!decoded) { return Result<SpellVisual>::failure(decoded.error()); }
        frames.push_back(std::move(decoded).value());
    }
    const size_t timeline = orders ? orders : size_t(1 - order) * frames.size();
    if (timeline > 4096) { return Result<SpellVisual>::failure(make_error("Scripted visual timeline too long")); }
    for (size_t i = 0; i < timeline; ++i)
    {
        size_t index = i % frames.size();
        if (orders)
        {
            const unsigned value = entry[16 + header[5] * 2 + i];
            if (!value || value > frames.size()) { return Result<SpellVisual>::failure(make_error("Invalid scripted visual frame order")); }
            index = value - 1;
        }
        result.frames_.push_back(frames[index]);
    }
    result.texture_frames_ = result.frames_.size();
    return Result<SpellVisual>::success(std::move(result));
}

auto SpellVisual::shake_frame(const std::vector<uint8_t>& source, const std::vector<uint8_t>& previous, unsigned remaining) -> std::vector<uint8_t>
{
    if (source.size() != 640u * 480 * 4 || previous.size() != source.size() || !remaining)
    {
        fatal("46C34D invalid shake framebuffer");
    }
    auto image = previous;
    if (remaining & 1) { std::copy_n(source.begin() + 8, 307198 * 4, image.begin()); }
    else
    {
        std::copy_n(source.begin(), 307198 * 4, image.begin() + 8);
    }
    return image;
}

auto SpellVisual::create(const std::filesystem::path& root, bool healing1, bool blessing3) -> Result<SpellVisual>
{
    unsigned skill = 88;
    if (blessing3) { skill = 3; }
    else if (healing1) { skill = 1; }
    return create_strengthening_status(root, skill, 0);
}

auto SpellVisual::create_sleep2(const std::filesystem::path& root) -> Result<SpellVisual>
{
    return create_strengthening_status(root, 2, 0);
}

auto SpellVisual::create_strengthening_status(const std::filesystem::path& root, unsigned skill, unsigned cursor) -> Result<SpellVisual>
{
    auto loaded = read_spell_metadata(root, skill, cursor);
    if (!loaded) { return Result<SpellVisual>::failure(loaded.error()); }
    const auto& meta = loaded.value();
    const auto& entry = meta.bytes;
    const unsigned visual = meta.visual;
    const unsigned dispatch = meta.dispatch;
    const unsigned color = meta.color;
    const unsigned tint = meta.tint;
    ResourceReader reader(entry);
    std::array<unsigned, 8> header{};
    for (unsigned i = 0; i < 8; ++i) { header[i] = reader.number(i * 2); }
    if (!reader || !header[0] || header[0] > 4096 || !header[3] || header[3] > 640 || !header[4] || header[4] > 480 || header[5] > 256 || !header[7])
    {
        return Result<SpellVisual>::failure(make_error("Invalid spell CEL header"));
    }
    SpellVisual result;
    result.anchor_x_ = int(header[3] / 2);
    result.texture_visual_ = visual + cursor + 1;
    if (header[1] == 65535) { result.anchor_x_ = -1; }
    else if (header[1]) { result.anchor_x_ = int(header[1]); }
    result.anchor_y_ = int(header[4]);
    if (header[2] == 65535) { result.anchor_y_ = -1; }
    else if (header[2]) { result.anchor_y_ = int(header[2]); }
    if (dispatch == 6 || dispatch == 10)
    {
        // 46BD98/46D072 use the cell-local bitmap size, not the ordinary CEL anchor.
        result.anchor_x_ = int(header[3] / 2);
        result.anchor_y_ = int(header[4]);
    }
    result.tint_amount_ = tint;
    result.tint_source_ = color;
    result.frame_delay_ = header[7] * 10;
    result.amounts_.fill(-1);
    // 463EA6 advances past an order table only for a positive signed count.
    const int order_count = int16_t(header[6]);
    size_t order_bytes = 0;
    if (order_count > 0) { order_bytes = unsigned(order_count); }
    const size_t directory = 16 + header[5] * 2 + order_bytes, data = directory + header[0] * 8;
    if (!reader.extent(16, data - 16)) { return Result<SpellVisual>::failure(reader.error()); }
    for (unsigned i = 0; i < header[5]; ++i) { result.amounts_[entry[16 + i]] = entry[16 + header[5] + i]; }
    std::vector<Skill32Visual::Frame> frames;
    for (unsigned i = 0; i < header[0]; ++i)
    {
        size_t off = reader.number(directory + i * 8, 4), size = reader.number(directory + i * 8 + 4, 4);
        if (!reader || off > entry.size() - data || size > entry.size() - data - off) { return Result<SpellVisual>::failure(make_error("004/005 CEL extent")); }
        auto frame = Skill32Visual::try_decode({ entry.begin() + data + off, entry.begin() + data + off + size }, header[3], header[4]);
        if (!frame) { return Result<SpellVisual>::failure(frame.error()); }
        frames.push_back(std::move(frame).value());
    }
    if (order_count <= 0)
    {
        // 46B9A9/46BD98 repeat the whole directory abs(count)+1 times.
        const unsigned passes = unsigned(-order_count) + 1;
        for (unsigned pass = 0; pass < passes; ++pass)
        {
            for (const auto& frame : frames) { result.frames_.push_back(frame); }
        }
    }
    else
    {
        for (unsigned i = 0; i < order_bytes; ++i)
        {
            unsigned index = entry[16 + header[5] * 2 + i];
            if (!index || index > frames.size()) { return Result<SpellVisual>::failure(make_error("005 CEL order")); }
            result.frames_.push_back(frames[index - 1]);
        }
    }
    result.texture_frames_ = result.frames_.size();
    return Result<SpellVisual>::success(std::move(result));
}

auto SpellVisual::tint_source() const -> unsigned { return tint_source_; }

auto SpellVisual::texture_visual() const -> unsigned { return texture_visual_; }

auto SpellVisual::texture_frame(size_t timeline) const -> size_t
{
    if (timeline < prefix_frames_) { return 0; }
    return std::min(timeline - prefix_frames_, texture_frames_ - 1);
}

SpellVisual::SpellVisual(const std::filesystem::path& root)
{
    auto result = create(root);
    if (!result)
    {
        fatal(result.error());
    }
    *this = std::move(result).value();
}

auto SpellVisual::anchor_x() const -> int { return anchor_x_; }

auto SpellVisual::anchor_y() const -> int { return anchor_y_; }

auto SpellVisual::tint_amount() const -> unsigned { return tint_amount_; }

auto SpellVisual::frames() const -> const std::vector<s2ne::Skill32Visual::Frame>& { return frames_; }

auto SpellVisual::current() const -> const s2ne::Skill32Visual::Frame& { return frames_.at(frame_); }

auto SpellVisual::frame_at(size_t index) const -> const s2ne::Skill32Visual::Frame& { return frames_.at(index); }

auto SpellVisual::frame_delay() const -> unsigned { return frame_delay_; }

auto SpellVisual::prepend_timeline(unsigned count) -> void
{
    const auto first = frames_.front();
    frames_.insert(frames_.begin(), count, first);
    prefix_frames_ = count;
}

auto SpellVisual::extend_timeline(unsigned count) -> void
{
    const auto last = frames_.back();
    for (unsigned i = 0; i < count; ++i) { frames_.push_back(last); }
}

auto SpellVisual::amount(unsigned color) const -> int { return amounts_.at(color); }

auto SpellVisual::frame() const -> size_t { return frame_; }

auto SpellVisual::done() const -> bool { return frame_ == frames_.size(); }

auto SpellVisual::presented() -> void { presented_ = true; }

auto SpellVisual::tick(unsigned ms, bool accelerated) -> void
{
    if (done())
    {
        return;
    }
    elapsed_ += ms;
    unsigned delay = frame_ < prefix_frames_ ? 20u : frame_delay_;
    if (accelerated) { delay = std::max(1u, delay / 4); }
    if (presented_ && elapsed_ >= delay)
    {
        ++frame_;
        elapsed_ = 0;
        presented_ = false;
    }
}
}    //namespace s2ne
