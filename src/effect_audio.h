#pragma once
#include "resource_result.h"
#include <SDL3_mixer/SDL_mixer.h>
#include <array>
namespace s2ne
{
int original_effect_channel(unsigned id, unsigned requested, unsigned lastId, int last,
    std::span<const bool> loaded, std::span<const bool> playing);
class EffectAudio
{
    MIX_Mixer* mixer_{};
    std::array<MIX_Track*, 16> tracks_{};
    std::vector<MIX_Audio*> decoded_;
    std::array<unsigned, 16> loaded_{};
    std::vector<uint8_t> sounds_;
    unsigned sound_count_{};
    unsigned last_id_{};
    int last_ = -1, volume_ = 100;
    static unsigned number(std::span<const uint8_t> b, size_t p, unsigned n = 4);

public:
    EffectAudio() = default;
    EffectAudio(const EffectAudio&) = delete;
    EffectAudio& operator=(const EffectAudio&) = delete;
    ~EffectAudio();
    Result<bool> start(MIX_Mixer* mixer, const std::filesystem::path& root);
    Result<bool> volume(int value);
    Result<unsigned> play(unsigned id, unsigned channel = 0);
    Result<bool> stop();
};
}    //namespace s2ne
