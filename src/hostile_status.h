#pragma once
#include "combat.h"
#include "events.h"
namespace s2ne
{
std::array<unsigned char, 314>& ensure_original_status_runtime(Events::Unit& target);
int original_status_hit_chance(int d, s2ne::Random& random,
    std::span<const int, 256> config, unsigned difficulty, uint32_t seconds, bool conditions_mode);
// 466544 -> 467625 -> 46803D: bounded zero-power hostile timed statuses.
struct HostileStatus
{
    struct Packet
    {
        int chance{}, roll{}, duration{};
        bool hit{}, changed{}, immune{};
    };
    static Result<Packet> resolve(Events::Unit& target, const Events::Unit& actor,
        s2ne::Random& random, std::span<const int, 256> config, unsigned difficulty,
        uint32_t seconds, bool conditions_mode, unsigned effect, unsigned exclusions, int duration, int power = 0, int hit_base = 0, bool movement_excluded = false, bool bypass_immunity = false, bool preserve_sleep = false);
};
}    //namespace s2ne
