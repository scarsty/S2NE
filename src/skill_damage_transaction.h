#pragma once
#include "death_dispatch.h"
#include "skill_damage_resolution.h"
#include "skills.h"
namespace s2ne
{
// Single94 staging boundary, with optional post-continuation live settlement.
class SkillDamageTransaction
{
    SkillDamageFormula formula_;
    SkillDamageResolution resolution_;
    DamageFormula damage_formula_;
    std::array<int, 256> config_{};

public:
    struct Context
    {
        SkillDamageResolution::HitInput hit;
        SkillDamageResolution::DamageContext damage;
        int elevation{};
        uint32_t seconds{};
        unsigned payment_state{};
        bool original_second_partition{}, target_runtime_known{}, synchronous_death_ready{}, computer{}, player_controlled{};
        bool defer_settlement{};
        bool defer_payment{};
        bool departure_ready{};
        const Events::Unit* partner{};
    };
    enum class Failure
    {
        none,
        gate,
        unknown_runtime,
        scripted_death,
        resurrection_consumption,
        award
    };
    struct Result
    {
        bool applied{}, hit{}, revived{}, reverse_heal{};
        Failure failure{ Failure::gate };
        int chance{}, roll{}, damage{}, healed{}, raw_xp{}, proficiency{}, hp_snapshot{};
        bool killed{};
        unsigned consumed_item{};
    };
    static bool target_supported(const Events& events, const Events::Unit& target);
    using Award = Skills::AwardAdapter;
    SkillDamageTransaction() = default;
    static s2ne::Result<SkillDamageTransaction> create(const std::filesystem::path& root);
    explicit SkillDamageTransaction(const std::filesystem::path& root);
    s2ne::Result<int> kill_experience(const Events& resources, const Events::Unit& actor, const Events::Unit& target, int hp_snapshot) const;
    struct AreaResult
    {
        std::vector<Result> targets;
        int raw_xp{}, proficiency{};
    };
    // 原46D431预估模式不抽签、不执行死亡／支付；复用实击公式与修正器。
    s2ne::Result<SkillDamageResolution::Resolution> preview(const Skills::Record& record,
        const Events::Unit& actor, const Events::Unit& target, const Events& resources, Context ctx) const;
    s2ne::Result<AreaResult> execute_area(Skills& menu, Events::Unit& actor,
        std::vector<Events::Unit>& targets, const Events::Unit& center, const Events& resources,
        s2ne::Random& random, const std::vector<Context>& contexts, const Award& award,
        std::vector<uint8_t>& army_inventory, const PromotionTransaction& equipment, Events::Unit* partner = nullptr) const;
    // The caller must pass a requested original94 record and the actual map
    // triples. The function stages unit/RNG copies; adapters see staged data only.
    Result execute(Skills& menu, Events::Unit& actor, Events::Unit& target, const Events& resources,
        s2ne::Random& random, const Context& ctx, const Award& award,
        std::vector<uint8_t>* army_inventory = nullptr, const PromotionTransaction* equipment = nullptr, bool area_target = false) const;
    s2ne::Result<bool> settle(const Skills::Record& record, Events::Unit& actor, const Events::Unit& target,
        const Events& resources, s2ne::Random& random, const Context& context, const Result& outcome,
        const Award& award, std::vector<uint8_t>& inventory) const;
};
}    //namespace s2ne
