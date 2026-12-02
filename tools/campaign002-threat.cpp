#include "battle.h"
#include "save_bridge.h"
#include "skills.h"
#include <iostream>
#include <map>
#include <queue>
int main(int argc, char** argv)
{
    if (argc != 4) { return 2; }
    const auto root = std::filesystem::current_path();
    auto saved = s2ne::Save::load(argv[1], 302);
    auto world = s2ne::SaveBridge::restore(root, saved);
    auto battle = s2ne::Battle::load(root, world.events.map_id);
    battle.set_hostile_resources(world.events);
    auto target = world.events.units.at(6);
    if (std::string(argv[2]) == "routes")
    {
        using Point = std::pair<int, int>;
        std::map<Point, std::vector<std::pair<Point, int>>> adjacent;
        for (const auto& edge : battle.observed_movement_edges(world.events.units, 6, true)) { adjacent[{ edge[0], edge[1] }].push_back({ { edge[2], edge[3] }, edge[4] }); }
        auto reachable = [&](Point start, int budget)
        {
            std::map<Point, int> distance;
            using Node = std::pair<int, Point>;
            std::priority_queue<Node, std::vector<Node>, std::greater<Node>> queue;
            distance[start] = 0;
            queue.push({ 0, start });
            while (!queue.empty())
            {
                auto [cost, point] = queue.top();
                queue.pop();
                if (distance[point] != cost) { continue; }
                for (const auto& [next, step] : adjacent[point])
                {
                    const int total = cost + step;
                    if (total <= budget && (!distance.contains(next) || total < distance[next]))
                    {
                        distance[next] = total;
                        queue.push({ total, next });
                    }
                }
            }
            return distance;
        };
        const auto first = reachable({ target.x, target.y }, target.action_points - 8);
        for (const auto& [point, cost] : first)
        {
            if (battle.occupant(world.events.units, { point.first, point.second }) >= 0 && point != Point{ target.x, target.y }) { continue; }
            for (const auto& [second, nextCost] : reachable(point, 45 + 5 - 8))
            {
                if (battle.occupant(world.events.units, { second.first, second.second }) >= 0 && second != Point{ target.x, target.y }) { continue; }
                std::cout << point.first << ',' << point.second << ',' << cost << ',' << second.first << ',' << second.second << ',' << nextCost << '\n';
            }
        }
        return 0;
    }
    target.x = std::stoi(argv[2]);
    target.y = std::stoi(argv[3]);
    for (size_t index = 0; index < world.events.units.size(); ++index)
    {
        const auto& original = world.events.units[index];
        if (!original.hostile() || original.hp <= 0 || original.first_turn > int(world.turn) + 1) { continue; }
        const auto edges = battle.observed_movement_edges(world.events.units, index, true);
        using Point = std::pair<int, int>;
        std::map<Point, std::vector<std::pair<Point, int>>> adjacent;
        for (const auto& edge : edges) { adjacent[{ edge[0], edge[1] }].push_back({ { edge[2], edge[3] }, edge[4] }); }
        std::map<Point, int> distance;
        using Node = std::pair<int, Point>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> queue;
        Point start{ original.x, original.y };
        distance[start] = 0;
        queue.push({ 0, start });
        while (!queue.empty())
        {
            const auto [cost, point] = queue.top();
            queue.pop();
            if (distance[point] != cost) { continue; }
            for (const auto& [next, step] : adjacent[point])
            {
                const int total = cost + step;
                if (total > original.action_points - 8) { continue; }
                if (!distance.contains(next) || total < distance[next])
                {
                    distance[next] = total;
                    queue.push({ total, next });
                }
            }
        }
        std::map<unsigned, Point> threats;
        for (const auto& [point, cost] : distance)
        {
            auto actor = original;
            actor.x = point.first;
            actor.y = point.second;
            actor.action_points -= cost;
            const int attackCost = world.events.battle_config[6] - ((actor.abilities & 0x20000000u) ? 4 : 0);
            if (actor.action_points >= attackCost && !threats.contains(0))
            {
                for (const auto& action : world.events.action_records(actor))
                {
                    if (!battle.action_targets(world.events, actor, action, std::span(&target, 1), std::span(&actor, 1), 0).empty())
                    {
                        threats[0] = point;
                        break;
                    }
                }
            }
            for (bool second : { false, true })
            {
                s2ne::Skills skills(root);
                s2ne::Skills::Context context{};
                context.second = second;
                context.computer = true;
                context.army_da_nonzero = world.events.army_modes && (*world.events.army_modes)[1] != 0;
                context.suppress_first = world.events.flags[8] != 0;
                context.suppress_second = world.events.flags[9] != 0;
                skills.open(actor, context);
                auto groups = skills.groups();
                skills.set_area_valid([&](int x, int y)
                    {
                        return battle.valid({ x, y });
                    });
                skills.set_area_elevation([&](int x, int y)
                    {
                        return battle.cell({ x, y }).elevation;
                    });
                for (const auto& group : groups)
                {
                    for (const auto& record : group.records)
                    {
                        if (threats.contains(record.id) || !skills.select_record(record.id) || skills.resource_failure(actor, record) != s2ne::Skills::Failure::none) { continue; }
                        if (!skills.damage_supported() && !skills.drain_supported() && !skills.hostile_status_supported() && !skills.sleep2_supported()) { continue; }
                        bool hit = skills.hostile_in_range(actor, target);
                        if (!hit && skills.status_area_supported() && skills.status_area_target(actor, target))
                        {
                            for (int y = target.y - 6; y <= target.y + 6 && !hit; ++y)
                            {
                                for (int x = target.x - 6; x <= target.x + 6 && !hit; ++x)
                                {
                                    if (!battle.valid({ x, y })) { continue; }
                                    auto center = target;
                                    center.x = x;
                                    center.y = y;
                                    hit = skills.sleep2_center_in_range(actor, center) && skills.sleep2_area(center, target);
                                }
                            }
                        }
                        if (hit) { threats[record.id] = point; }
                    }
                }
            }
        }
        for (const auto& [skill, point] : threats)
        {
            std::cout << "enemy=" << index << " first_turn=" << original.first_turn << " skill=" << skill << " origin=" << point.first << ',' << point.second << " movement_cost=" << distance[point] << " remaining_ap=" << original.action_points - distance[point] << " target=" << target.x << ',' << target.y << '\n';
        }
    }
}
