#pragma once
#include "ending.h"

namespace s2ne
{
// 原41FA56／41F80C：独立文字层自画面底部向上滚动，返回而非终止剧情。
class ScrollText
{
    Menu font_;
    std::vector<uint8_t> background_;
    std::vector<std::vector<uint8_t>> rows_;
    unsigned elapsed_{};
    int top_{ 478 }, visible_{ 2 }, source_{}, remaining_{};
    std::array<uint8_t, 3> ink_{};
    bool done_{};
    std::vector<std::vector<uint8_t>> previews_;
    std::vector<unsigned> preview_delays_;
    size_t preview_{};
    unsigned preview_elapsed_{};
    bool preview_presented_{};

public:
    ScrollText(const std::filesystem::path& root, unsigned background, unsigned text, Disc disc);
    ScrollText(Menu font, std::vector<uint8_t> strings, unsigned text, std::vector<uint8_t> background, std::array<uint8_t, 3> ink);
    bool done() const;
    void cancel();
    void tick(unsigned milliseconds);
    void frame_presented();
    std::vector<uint8_t> draw() const;
};
}    //namespace s2ne
