#include "skill94_visual.h"

namespace s2ne
{
auto Skill94Visual::try_parse(const std::vector<uint8_t>& entry) -> Result<std::vector<Skill32Visual::Frame>>
{
    if (entry.size() < 16)
    {
        return Result<std::vector<Skill32Visual::Frame>>::failure(make_error("Truncated sword94 header"));
    }
    const unsigned count = word(entry, 0), width = word(entry, 6), height = word(entry, 8), blends = word(entry, 10);
    const int order_count = int16_t(word(entry, 12));
    const size_t order_bytes = order_count > 0 ? size_t(order_count) : 0;
    const size_t directory = 16 + size_t(blends) * 2 + order_bytes;
    const size_t data = directory + size_t(count) * 8;
    if (!count || count > 4096 || !width || width > 640 || !height || height > 480 || blends > 256 || entry.size() < data)
    {
        return Result<std::vector<Skill32Visual::Frame>>::failure(make_error("Invalid sword94 directory"));
    }
    std::vector<Skill32Visual::Frame> result;
    for (unsigned i = 0; i < count; ++i)
    {
        size_t off = dword(entry, directory + i * 8), length = dword(entry, directory + i * 8 + 4);
        if (off > entry.size() - data || length > entry.size() - data - off)
        {
            return Result<std::vector<Skill32Visual::Frame>>::failure(make_error("Invalid sword94 frame extent"));
        }
        auto frame = Skill32Visual::try_decode({ entry.begin() + data + off, entry.begin() + data + off + length }, width, height);
        if (!frame)
        {
            return Result<std::vector<Skill32Visual::Frame>>::failure(frame.error());
        }
        frame.value().texture_visual = 85;
        frame.value().texture_frame = i;
        result.push_back(std::move(frame).value());
    }
    return Result<std::vector<Skill32Visual::Frame>>::success(std::move(result));
}

auto Skill94Visual::parse(const std::vector<uint8_t>& entry) -> std::vector<s2ne::Skill32Visual::Frame>
{
    auto result = try_parse(entry);
    if (!result)
    {
        fatal(result.error());
    }
    return std::move(result).value();
}

auto Skill94Visual::create(const std::filesystem::path& root) -> Result<Skill94Visual>
{
    auto entry = read_spell_entry(root, 94, 84, 233, 35);
    if (!entry)
    {
        return Result<Skill94Visual>::failure(entry.error());
    }
    auto frames = try_parse(entry.value());
    if (!frames)
    {
        return Result<Skill94Visual>::failure(frames.error());
    }
    Skill94Visual result;
    result.frames_ = std::move(frames).value();
    return Result<Skill94Visual>::success(std::move(result));
}

Skill94Visual::Skill94Visual(const std::filesystem::path& root)
{
    auto result = create(root);
    if (!result)
    {
        fatal(result.error());
    }
    *this = std::move(result).value();
}

auto Skill94Visual::frames() const -> const std::vector<s2ne::Skill32Visual::Frame>& { return frames_; }

auto Skill94Visual::current() const -> const s2ne::Skill32Visual::Frame& { return frames_.at(frame_); }

auto Skill94Visual::frame() const -> size_t { return frame_; }

auto Skill94Visual::done() const -> bool { return frame_ == frames_.size(); }

auto Skill94Visual::presented() -> void { presented_ = true; }

auto Skill94Visual::tick(unsigned ms, bool accelerated) -> void
{
    if (done())
    {
        return;
    }
    elapsed_ += ms;
    if (presented_ && elapsed_ >= (accelerated ? 12u : 50u))
    {
        ++frame_;
        elapsed_ = 0;
        presented_ = false;
    }
}
}    //namespace s2ne
