#include "battle.h"
#include "save_bridge.h"
#include "skill94_transaction.h"
#include <iostream>
int main(int argc, char** argv)
{
    if (argc != 2) { return 2; }
    const auto root = std::filesystem::current_path();
    auto world = s2ne::SaveBridge::restore(root, s2ne::Save::load(argv[1], 302));
    auto battle = s2ne::Battle::load(root, world.events.map_id);
    battle.set_hostile_resources(world.events);
    s2ne::Skill94Transaction formula(root);
    const auto& target = world.events.units.at(10);
    for (unsigned index : { 0u, 1u, 2u, 3u, 4u })
    {
        const auto& actor = world.events.units.at(index);
        for (bool second : { false, true })
        {
            s2ne::Skills skills(root);
            skills.open(actor, { .second = second });
            skills.set_area_valid([&](int x, int y)
                {
                    return battle.valid({ x, y });
                });
            skills.set_area_elevation([&](int x, int y)
                {
                    return battle.cell({ x, y }).elevation;
                });
            const auto groups = skills.groups();
            for (const auto& group : groups)
            {
                for (const auto& record : group.records)
                {
                    if (!skills.select_record(record.id) || !skills.damage_supported() || skills.resource_failure(actor, record) != s2ne::Skills::Failure::none) { continue; }
                    s2ne::Skill94Transaction::Context ctx;
                    auto actorTerrain = battle.terrain_effect(world.events, actor, { actor.x, actor.y }).bytes;
                    auto targetTerrain = battle.terrain_effect(world.events, target, { target.x, target.y }).bytes;
                    ctx.hit = { actor.learned_proficiency[record.group], target.learned_proficiency[record.group], actor.fencing, target.fencing, target.tactics, int(int8_t(actorTerrain[1])), int(int8_t(targetTerrain[2])), actor.st, target.st };
                    ctx.elevation = s2ne::terrain_height_difference(battle.cell({ actor.x, actor.y }).elevation, battle.cell({ target.x, target.y }).elevation, world.events.difficulty == 1);
                    ctx.damage.difficulty = world.events.difficulty;
                    ctx.damage.friendly_army = true;
                    ctx.damage.attack_mode = battle.attack_mode({ actor.x, actor.y }, { target.x, target.y }, target.direction, world.events.difficulty == 1);
                    ctx.damage.target_status39 = battle.physical_status(target, 0x39);
                    ctx.damage.target_status3c = battle.physical_status(target, 0x3C);
                    ctx.damage.target_status3d = battle.physical_status(target, 0x3D);
                    ctx.damage.target_status3f = battle.physical_status(target, 0x3F);
                    ctx.damage.target_special13 = world.events.equipment_special(target, 13);
                    const auto masks = world.events.skill_class_masks(target);
                    ctx.damage.profession_resistance = masks[0];
                    ctx.damage.profession_weakness = masks[1];
                    auto result = formula.preview(record, actor, target, world.events, ctx);
                    if (result)
                    {
                        std::cout << "actor=" << index << " skill=" << record.id << " chance=" << result.value().chance << " damage=" << result.value().damage << " terrain=" << int(int8_t(actorTerrain[1])) << ',' << int(int8_t(targetTerrain[2])) << " direction=" << ctx.damage.attack_mode << " ap=" << actor.action_points << " mp=" << actor.mp << " st=" << actor.st << '\n';
                        if (skills.hostile_in_range(actor, target)) { std::cout << " direct-target=10\n"; }
                        if (!skills.status_area_supported() || !skills.status_area_target(actor, target)) { continue; }
                        for (int y = target.y - 6; y <= target.y + 6; ++y)
                        {
                            for (int x = target.x - 6; x <= target.x + 6; ++x)
                            {
                                if (!battle.valid({ x, y })) { continue; }
                                auto center = target;
                                center.x = x;
                                center.y = y;
                                if (!skills.sleep2_center_in_range(actor, center) || !skills.sleep2_area(center, target)) { continue; }
                                bool friendly = false;
                                for (const auto& unit : world.events.units)
                                {
                                    if (unit.hp > 0 && (unit.status_flags & 0x80) && !unit.hostile() && skills.status_area_target(actor, unit) && skills.sleep2_area(center, unit)) { friendly = true; }
                                }
                                if (!friendly) { std::cout << " safe-center=" << x << ',' << y << '\n'; }
                            }
                        }
                    }
                }
            }
        }
    }
}
