#pragma once
#include "resource_result.h"
#include "scripted_movement.h"
#include <array>

namespace s2ne
{
Result<std::vector<uint8_t>> load_dr_illustration(const std::filesystem::path& root, unsigned id);
struct DrStage
{
    struct DialogueLine
    {
        int speaker{}, music_before{}, music_after{};
        std::vector<uint8_t> name, text;
    };
    struct ScriptEvent
    {
        unsigned type{}, completion_flag{};
        std::array<int, 4> operands{};
        std::vector<DialogueLine> lines;
    };
    unsigned id{}, map_id{}, music{}, width{}, height{}, scenery_count{}, special_count{};
    std::array<uint8_t, 27> header{};
    std::vector<uint8_t> data, map_record;
    std::vector<std::array<uint8_t, 94>> units;
    std::vector<ScriptEvent> events;
    static Result<DrStage> load(const std::filesystem::path& root, unsigned id);
};
class DrBattleScript
{
    std::vector<DrStage::ScriptEvent> events_;
    std::optional<size_t> pending_;
    size_t line_{};
    Track movement_;
    std::optional<size_t> moving_actor_;
    std::optional<size_t> acting_actor_, acting_event_;
    unsigned action_elapsed_{}, action_frames_{};
    std::optional<unsigned> announced_turn_;
    std::vector<unsigned> dead_roles_;
    std::vector<std::pair<unsigned, std::array<unsigned, 4>>> inventories_;
    std::array<unsigned, 255> stock_{};
    bool story_{};
    void complete(Events& events, size_t index);

public:
    enum class Outcome
    {
        ongoing,
        victory,
        defeat
    };
    explicit DrBattleScript(const DrStage& stage);
    const DrStage::DialogueLine* dialogue() const;
    bool busy() const;
    bool finished() const;
    unsigned item_count(unsigned item) const;
    Outcome outcome(const Events& events, const Battle& battle) const;
    void confirm(Events& events);
    Result<bool> tick(Events& events, Battle& battle, unsigned milliseconds);
};
}    //namespace s2ne
