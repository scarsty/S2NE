#pragma once
#include "resource_result.h"
#include <cstdint>
#include <vector>

namespace s2ne
{
class Skill32Visual
{
public:
    struct Frame
    {
        unsigned width{}, height{};
        std::vector<uint8_t> pixels;
        unsigned texture_visual{}, texture_frame{};
    };

    static Result<Frame> try_decode(const std::vector<uint8_t>& bytes, unsigned expected_width = 0, unsigned expected_height = 0);
};
}    //namespace s2ne
