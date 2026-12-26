#include "skill_visual.h"

namespace s2ne
{
auto Skill32Visual::try_decode(const std::vector<uint8_t>& bytes, unsigned expected_width, unsigned expected_height) -> Result<Frame>
{
    if (bytes.size() < 4)
    {
        return Result<Frame>::failure(make_error("Truncated original skill frame"));
    }
    int w = int(int16_t(word(bytes, 0))) + 1, h = int(int16_t(word(bytes, 2))) + 1;
    if (w <= 0 || h <= 0 || w > 640 || h > 480)
    {
        return Result<Frame>::failure(make_error("Invalid skill frame dimensions"));
    }
    (void)expected_width;
    (void)expected_height;
    Frame result{ unsigned(w), unsigned(h), {} };
    size_t size = size_t(w) * h;
    result.pixels.reserve(size);
    for (size_t p = 4; p < bytes.size();)
    {
        unsigned code = bytes.at(p++), n = code ? code & 127 : 1;
        if (n > size - result.pixels.size())
        {
            return Result<Frame>::failure(make_error("Original skill run overflow"));
        }
        if (!code)
        {
            result.pixels.push_back(0);
            continue;
        }
        unsigned source = code & 128 ? n : 1;
        if (source > bytes.size() - p)
        {
            return Result<Frame>::failure(make_error("Truncated original skill run"));
        }
        if (code & 128)
        {
            while (n--)
            {
                result.pixels.push_back(bytes.at(p++));
            }
        }
        else
        {
            auto color = bytes.at(p++);
            result.pixels.insert(result.pixels.end(), n, color);
        }
    }
    if (result.pixels.size() != size)
    {
        return Result<Frame>::failure(make_error("Incomplete original skill frame"));
    }
    return Result<Frame>::success(std::move(result));
}
}    //namespace s2ne
