#include "prologue.h"
#include "initialization.h"

namespace s2ne
{
auto Prologue::damage_area_poses() const -> std::vector<Events::Unit>
{
    auto units = events.units;
    for (unsigned target : damage_area_hidden_)
    {
        auto relocated = damage_participant(target);
        if (!relocated)
        {
            report_error(relocated.error());
            continue;
        }
        units.at(relocated.value()).status_flags &= ~0x80u;
    }
    return units;
}

auto Prologue::damage_participant(size_t index) const -> Result<size_t>
{
    if (!damage_area_baseline_) { return Result<size_t>::failure(make_error("Damage participant baseline unavailable")); }
    return events.relocated_unit(damage_area_baseline_->units, index);
}

auto Prologue::advance_growth() -> void
{
    Progression progression(root_);
    Promotion promotion(root_);
    while (growth_finish_)
    {
        if (growth_ && growth_->experience_notice() > 0)
        {
            growth_presented_ = false;
            growth_elapsed_ = 0;
            return;
        }
        if (reward_growth_external_)
        {
            if (!growth_->learning_name().empty())
            {
                growth_presented_ = false;
                growth_elapsed_ = 0;
                return;
            }
            const bool prepared = growth_->prepare(promotion, [this]
                {
                    return growth_seconds_;
                });
            if (!prepared || !growth_->step())
            {
                auto finish = std::move(growth_finish_);
                growth_finish_ = {};
                reward_growth_external_ = false;
                finish(prepared);
                // 技能结算回调读取完结果后释放，不能让下次物攻把旧施法者写入新获奖槽。
                if (!growth_active()) { growth_.reset(); }
                return;
            }
        }
        if (!growth_)
        {
            if (growth_award_cursor_ == growth_awards_.size())
            {
                events.units = std::move(growth_units_);
                battle_->mutate_random([&](RandomStream& random, uint32_t)
                    {
                        random.restore(growth_random_);
                        return true;
                    });
                auto finish = std::move(growth_finish_);
                growth_finish_ = {};
                finish(true);
                return;
            }
            const auto& award = growth_awards_[growth_award_cursor_];
            growth_.emplace(progression.stage(growth_units_.at(award.actor), RandomStream(growth_random_), award.raw_xp, false, events.difficulty, true));
            if (growth_->experience_notice() > 0) { continue; }
        }
        if (!growth_->prepare(promotion, [this]
                {
                    return growth_seconds_;
                }))
        {
            growth_.reset();
            auto finish = std::move(growth_finish_);
            growth_finish_ = {};
            finish(false);
            return;
        }
        if (growth_->step())
        {
            const auto& u = growth_->unit();
            if (u.controllable() && !(u.status_flags & 0x20) && (u.status_flags & 0x80))
            {
                growth_presented_ = false;
                growth_elapsed_ = 0;
                return;
            }
            growth_->confirm();
            continue;
        }
        growth_units_.at(growth_awards_[growth_award_cursor_].actor) = growth_->unit();
        growth_random_ = growth_->random().state();
        growth_.reset();
        ++growth_award_cursor_;
    }
}

auto Prologue::finish_physical_death(size_t target, bool departure) -> void
{
    auto& unit = events.units.at(target);
    if (departure) { unit.status_flags &= ~0x80u; }
    else
    {
        unit.status_flags |= 0x20u;
    }
    if (unit.action_status_runtime)
    {
        unit.action_status_runtime->at(0x33) = uint8_t(unit.status_flags);
        unit.action_status_runtime->at(0x124) = uint8_t(unit.hp);
        unit.action_status_runtime->at(0x125) = uint8_t(unsigned(unit.hp) >> 8);
    }
    events.release_summon_slot(unit);
    events.rebuild_army_modes(0);
    battle_->set_hostile_resources(events);
    battle_->lock_skill94_death(false);
    battle_->resume_physical_death();
}

auto Prologue::connect_combat_progression() -> void
{
    if (events.s1_rules)
    {
        battle_->set_prestrike_dialogue([this](size_t attacker, size_t defender)
            {
                return start_prestrike_dialogue(attacker, defender);
            });
    }
    battle_->set_physical_loot_commit(physical_loot_commit_);
    battle_->set_physical_loot_finish(physical_loot_finish_);
    battle_->set_physical_growth([this](auto awards, auto finish)
        {
            growth_awards_.clear();
            for (const auto& award : awards)
            {
                if (award.raw_xp <= 0 || events.units.at(award.actor).hostile()) { continue; }
                auto found = std::find_if(growth_awards_.begin(), growth_awards_.end(), [&](const auto& a)
                    {
                        return a.actor == award.actor;
                    });
                if (found == growth_awards_.end()) { growth_awards_.push_back(award); }
                else
                {
                    found->raw_xp += award.raw_xp;
                }
            }
            growth_units_ = events.units;
            growth_award_cursor_ = 0;
            battle_->mutate_random([&](RandomStream& random, uint32_t seconds)
                {
                    growth_random_ = random.state();
                    growth_seconds_ = seconds;
                    return true;
                });
            growth_finish_ = std::move(finish);
            advance_growth();
        });
    battle_->set_physical_death_presenter([this](size_t, size_t target) -> Result<bool>
        {
            if (target >= events.units.size()) { return Result<bool>::failure(make_error("Original physical death target index")); }
            if ((events.units[target].status_flags & 0x10) && !events.army_status)
            {
                return Result<bool>::failure(make_error("Original summon army status baseline unavailable"));
            }
            if (!physical_death_baseline_)
            {
                physical_death_baseline_ = events;
                physical_death_camera_ = std::pair{ map_.camera_x, map_.camera_y };
            }
            events.units[target].status_flags &= ~0x20u;
            const bool departure = DeathDispatch::inspect(events, events.units[target].id).native_return == 0x11;
            auto disappear = [this, target, departure, previous = events.units]() mutable
            {
                auto relocated = events.relocated_unit(previous, target);
                auto exchange = battle_->relocate_physical_participants(events, previous);
                if (!relocated || !exchange)
                {
                    battle_->rollback_physical_exchange(events.units);
                    report_error(!relocated ? relocated.error() : exchange.error());
                    return;
                }
                target = relocated.value();
                auto pose = events.units;
                pose[target].hp = 1;
                // 死亡对白可先清除在场位；消失动画仍须使用可绘制的临时姿态。
                pose[target].status_flags = (pose[target].status_flags | 0x80u) & ~0x20u;
                if (departure || (events.units[target].status_flags & 0x40))
                {
                    if (!map_.begin_teleport_arrival(pose, unsigned(target), battle_->turn(), true))
                    {
                        battle_->rollback_physical_exchange(events.units);
                        report_error(make_error("Original physical454ED5 departure bitmap rejected"));
                        return;
                    }
                    physical_departure_ = target;
                    physical_departure_notice_ms_ = 400;
                    physical_departure_presented_ = false;
                    battle_->lock_skill94_death(true);
                    return;
                }
                auto candidate = map_;
                std::string disappearanceError;
                if (!candidate.begin_disappearance(pose, unsigned(target), battle_->turn(), animation_elapsed_, true, &disappearanceError))
                {
                    battle_->rollback_physical_exchange(events.units);
                    std::string reason = "Original physical death bitmap rejected target=" + std::to_string(target)
                        + " id=" + std::to_string(events.units[target].id)
                        + " appearance=" + std::to_string(events.units[target].appearance)
                        + " hp=" + std::to_string(events.units[target].hp)
                        + " flags=" + std::to_string(events.units[target].status_flags)
                        + " bitmap=" + (candidate.unit_bitmap_available(unsigned(target)) ? "present" : "missing") + " reason=" + disappearanceError;
                    report_error(make_error(std::move(reason)));
                    return;
                }
                auto sounded = play_death_effect();
                if (!sounded)
                {
                    battle_->rollback_physical_exchange(events.units);
                    report_error(sounded.error());
                    return;
                }
                map_ = std::move(candidate);
                skill94_death_commit_ = [this, target]()
                {
                    finish_physical_death(target, false);
                };
                skill94_death_presented_ = false;
                skill94_death_frame_ = 0;
                skill94_departure_ = false;
                battle_->lock_skill94_death(true);
            };
            if (!begin_synchronous_death(events.units[target].id, std::move(disappear), nullptr, true))
            {
                return Result<bool>::failure(make_error("Original physical synchronous death continuation unavailable"));
            }
            return Result<bool>::success(true);
        },
        [this](bool commit)
        {
            if (!commit && synchronous_death_baseline_ && (forced_action_parent_ || !suspended_actions_.empty()))
            {
                rollback_synchronous_death();
                set_campaign_blocker("Nested physical death transaction rolled back; continuation failed");
                return;
            }
            if (!commit && physical_death_baseline_)
            {
                auto units = std::move(events.units);
                events = std::move(*physical_death_baseline_);
                events.units = std::move(units);
                if (physical_death_camera_)
                {
                    map_.camera_x = physical_death_camera_->first;
                    map_.camera_y = physical_death_camera_->second;
                }
                sync_event_flags();
                skill94_death_commit_ = {};
                skill94_departure_ = false;
                physical_departure_.reset();
                map_.cancel_teleport_arrival();
                synchronous_death_return_ = {};
                synchronous_death_stack_.reset();
                synchronous_death_baseline_.reset();
                death_camera_baseline_.reset();
                battle_->lock_skill94_death(false);
                campaign_blocker_ = "Original physical death transaction rolled back; continuation failed";
                phase_ = Phase::campaign_blocked;
            }
            physical_death_baseline_.reset();
            physical_death_camera_.reset();
        });
    battle_->set_death_settlement([this](auto& units, size_t actor, size_t target)
        {
            queue_original_death(units, actor, target);
        });
    battle_->set_physical_settlement([this](auto& units, const Battle::PhysicalSettlement& result)
        {
            Progression progression(root_);
            Promotion promotion(root_);
            if (result.actor >= units.size())
            {
                report_error(make_error("Combat XP actor out of range"));
                return;
            }
            bool applied = battle_->mutate_random([&](RandomStream& random, uint32_t seconds)
                {
                    return progression.award_native(units[result.actor], random, result.raw_xp, promotion, [seconds]
                                          {
                                              return seconds;
                                          },
                                          0, false, events.difficulty)
                        .applied;
                });
            if (!applied && !units[result.actor].hostile())
            {
                report_error(make_error("Original combat progression rejected"));
                return;
            }
        });
}

auto Prologue::campaign() const -> Campaign&
{
    if (!campaign_)
    {
        campaign_.emplace(root_);
    }
    return *campaign_;
}

auto Prologue::sync_event_flags() -> void { map_.set_event_flags(events.flags); }

auto Prologue::banner(unsigned frame) -> Banner
{
    Banner b;
    while (frame-- && !b.done)
    {
        bool y_done = b.y == 159, x_done = b.turn_x == 249;
        if (y_done && x_done)
        {
            b.done = true;
            break;
        }
        int nextY;
        if (b.y < 100) { nextY = b.y + 24; }
        else if (b.y < 140) { nextY = b.y + 16; }
        else if (b.y < 150) { nextY = b.y + 8; }
        else
        {
            nextY = 159;
        }
        b.y = std::min(159, nextY);
        int nextTurnX;
        if (b.turn_x < 200) { nextTurnX = b.turn_x + 40; }
        else if (b.turn_x < 230) { nextTurnX = b.turn_x + 28; }
        else
        {
            nextTurnX = 249;
        }
        b.turn_x = std::min(249, nextTurnX);
        int nextNumberX;
        if (b.number_x > 439) { nextNumberX = b.number_x - 40; }
        else if (b.number_x > 386) { nextNumberX = b.number_x - 28; }
        else
        {
            nextNumberX = 358;
        }
        b.number_x = std::max(358, nextNumberX);
        b.strip = std::min(320, b.strip < 260 ? b.strip + 60 : b.strip + 30);
    }
    return b;
}

auto Prologue::next_story_disappearance() -> void
{
    while (story_disappearance_slot_ < 3)
    {
        int id = events.event_word(story_disappearance_event_, 5 + 2 * story_disappearance_slot_++);
        if (id <= 0)
        {
            continue;
        }
        auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
            {
                return int(u.id) == id && !u.hostile() && (synchronous_death_active() || ((u.status_flags & 0xA0) == 0x80));
            });
        if (role == events.units.end())
        {
            role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
                {
                    return int(u.id) == id && (synchronous_death_active() || ((u.status_flags & 0xA0) == 0x80));
                });
        }
        if (role == events.units.end())
        {
            continue;
        }
        std::string disappearanceError;
        // 后继旗标可重建地图；先同步再准备455048位图，避免下帧清空活动位图。
        sync_event_flags();
        auto pose = events.units;
        auto& visualRole = pose.at(size_t(role - events.units.begin()));
        // 455048脚本显式指定已死亡角色仍使用原位图，不能把展示预备态发布回军表。
        if (synchronous_death_active() && visualRole.hp <= 0)
        {
            visualRole.hp = 1;
            visualRole.status_flags = (visualRole.status_flags | 0x80u) & ~0x20u;
        }
        if (!map_.begin_disappearance(pose, unsigned(role - events.units.begin()), battle_ ? battle_->turn() : 1, animation_elapsed_, synchronous_death_active(), &disappearanceError))
        {
            if (synchronous_death_active())
            {
                rollback_synchronous_death();
                report_error(make_error("Original455048 synchronous disappearance unavailable: " + disappearanceError));
                return;
            }
            campaign_blocker_ = "Original455048 disappearance unavailable for role " + std::to_string(id) + ": " + disappearanceError;
            phase_ = Phase::campaign_blocked;
            return;
        }
        story_disappearance_unit_ = size_t(role - events.units.begin());
        map_.center(role->x, role->y);
        phase_ = Phase::story_disappearance;
        return;
    }
    event_ = story_disappearance_event_;
    line_ = 0;
    if (synchronous_death_active())
    {
        phase_ = Phase::battle;
        synchronous_death_stack_->finish_presentation();
        continue_synchronous_death();
        return;
    }
    if (events.line_count(event_))
    {
        phase_ = Phase::flag_dialogue;
        prepare();
        return;
    }
    events.complete(event_);
    if (battle_ && !story_stage()) { phase_ = Phase::battle; }
    dispatch_story();
}

auto Prologue::begin_story_animation(size_t event) -> bool
{
    if (!campaign_)
    {
        campaign_.emplace(root_);
    }
    auto group_result = Campaign::try_story_animation_group(events, event);
    if (!group_result)
    {
        report_error(group_result.error());
        campaign_blocker_ = group_result.error().message;
        phase_ = Phase::campaign_blocked;
        return false;
    }
    const auto group = std::move(group_result).value();
    std::vector<StoryPose> poses;
    bool turning = false;
    for (const auto& item : group.roles)
    {
        auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
            {
                return u.id == item.id && u.hostile() == group.hostile;
            });
        if (role == events.units.end())
        {
            continue;
        }
        if (role->status_flags & 0x10)
        {
            campaign_blocker_ = "Original alternate appearance animation requires runtime sequence table 440677";
            phase_ = Phase::campaign_blocked;
            return true;
        }
        unsigned facing = unsigned(item.direction) & 3, sequence = unsigned(item.action) + facing;
        auto frames = campaign_->try_animation_sequence_length(role->appearance, sequence);
        if (!frames)
        {
            report_error(frames.error());
            campaign_blocker_ = frames.error().message;
            phase_ = Phase::campaign_blocked;
            return false;
        }
        poses.push_back({ size_t(role - events.units.begin()), frames.value(), unsigned(item.action) / 4, role->action_state });
        turning = turning || role->direction != facing;
    }
    for (size_t i = group.begin; i <= group.end; ++i)
    {
        if (events.type(i) == 15 && events.event_word(i, 3) == events.event_word(event, 3))
        {
            events.complete(i);
        }
    }
    for (const auto& item : group.roles)
    {
        auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
            {
                return u.id == item.id && u.hostile() == group.hostile;
            });
        if (role == events.units.end())
        {
            continue;
        }
        role->direction = unsigned(item.direction) & 3;
        role->animation_action = turning ? 0 : unsigned(item.action) / 4;
        role->movement_pose = true;
        role->movement_frame = 0;
        role->action_state = 1;
    }
    story_poses_ = std::move(poses);
    story_pose_elapsed_ = 0;
    story_turning_ = turning;
    phase_ = Phase::story_animation;
    return true;
}

auto Prologue::story_stage() const -> bool { return events.stage != 140 && campaign().stage(events.stage).mode == 3; }

auto Prologue::dispatch_story(std::optional<size_t> battle_event) -> void
{
    if (scripted_battle_return_ && !battle_event)
    {
        phase_ = *scripted_battle_return_;
        scripted_battle_return_.reset();
        dispatch_campaign();
        return;
    }
    // A battle dispatch has already selected the event; unrelated battle triggers are not story events.
    const size_t end = battle_event ? *battle_event + 1 : events.event_count();
    for (size_t i = battle_event.value_or(0); i < end; ++i)
    {
        if (events.type(i) == 9 && (events.condition(i) == 5 || events.condition(i) == 7 || events.condition(i) == 8))
        {
            if (!original_flag_predicate(events, i).value()) { continue; }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        int flag = events.event_word(i, 3);
        if (!events.type(i) || flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
        {
            continue;
        }
        if (events.type(i) == 18 && events.condition(i) == 0)
        {
            if (!campaign_scripted_roles_adapter_)
            {
                set_campaign_blocker("Story carried-item transfer adapter unavailable");
                return;
            }
            auto transaction = campaign_scripted_roles_adapter_(events, i);
            if (!transaction || transaction->events.stage != events.stage)
            {
                set_campaign_blocker("Story carried-item transfer transaction rejected");
                return;
            }
            if (!transaction->eligible) { continue; }
            events = std::move(transaction->events);
            if (transaction->commit) { transaction->commit(); }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 21)
        {
            auto handled = begin_death_presentation(events, i, false);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return;
            }
            if (!handled.value()) { continue; }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 41 || events.condition(i) == 42))
        {
            auto handled = begin_death_presentation(events, i, false);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return;
            }
            if (!handled.value()) { continue; }
            if (scripted_action_event_) { return; }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 20)
        {
            auto handled = original_death_state_handler(events, i);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return;
            }
            if (!handled.value()) { continue; }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (dispatch_sound_event(i))
        {
            if (temporary_text_ || temporary_movie_ || events.type(i)) { return; }
            dispatch_story();
            return;
        }
        if (events.type(i) == 8 && events.condition(i) == 11)
        {
            auto begun = begin_death_presentation(events, i, false);
            if (!begun)
            {
                set_campaign_blocker(begun.error().message);
                return;
            }
            if (!begun.value()) { continue; }
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 34 || events.condition(i) == 35 || events.condition(i) == 37 || events.condition(i) == 38))
        {
            auto begun = begin_scripted_hp(events, i, false);
            if (!begun)
            {
                set_campaign_blocker(begun.error().message);
                return;
            }
            if (!begun.value()) { continue; }
            return;
        }
        if (events.type(i) == 12 && events.condition(i) == 40)
        {
            auto begun = begin_scripted_role_movement(events, i, false);
            if (!begun)
            {
                set_campaign_blocker(begun.error().message);
                return;
            }
            if (!begun.value()) { continue; }
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 30 || events.condition(i) == 39))
        {
            auto started = begin_scripted_teleport(events, i, false);
            if (!started)
            {
                set_campaign_blocker(started.error().message);
                return;
            }
            if (!started.value()) { continue; }
            return;
        }
        if (events.type(i) == 13 && (events.condition(i) == 5 || events.condition(i) == 6))
        {
            auto stored = original_death_state_handler(events, i);
            if (!stored)
            {
                set_campaign_blocker(stored.error().message);
                return;
            }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (auto predicate = original_role_predicate(events, i))
        {
            if (!*predicate)
            {
                continue;
            }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            if (dispatch_sound_event(i))
            {
                dispatch_story();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 15 && (events.condition(i) == 0 || events.condition(i) == 3))
        {
            begin_story_animation(i);
            return;
        }
        if (events.type(i) == 16 && (events.condition(i) == 0 || events.condition(i) == 4))
        {
            auto decoded_result = Campaign::try_story_movement_group(events, i);
            if (!decoded_result)
            {
                report_error(decoded_result.error());
                campaign_blocker_ = decoded_result.error().message;
                phase_ = Phase::campaign_blocked;
                return;
            }
            auto decoded = std::move(decoded_result).value();
            std::vector<std::pair<size_t, Battle::Point>> roles;
            for (const auto& item : decoded.roles)
            {
                auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
                    {
                        return u.id == item.id && u.hostile() == decoded.hostile;
                    });
                if (role != events.units.end())
                {
                    roles.push_back({ size_t(role - events.units.begin()), { item.x, item.y } });
                }
            }
            s2ne::Group group;
            if (!group.begin(*battle_, events, roles, decoded.camera))
            {
                campaign_blocker_ = "Original461808 parallel movement unavailable";
                phase_ = Phase::campaign_blocked;
                return;
            }
            story_group_units_.clear();
            for (auto item : roles)
            {
                story_group_units_.push_back(item.first);
            }
            if ((decoded.camera == 1 || decoded.camera == 3) && !roles.empty())
            {
                const auto& role = events.units[roles.front().first];
                map_.center(role.x, role.y);
            }
            for (size_t member = i; member < events.event_count() && member <= decoded.end; ++member)
            {
                if (events.type(member) == 16 && events.event_word(member, 3) == events.event_word(i, 3))
                {
                    events.complete(member);
                }
            }
            story_movement_return_ = story_stage() ? Phase::story_ready : phase_;
            group.apply(events.units);
            story_group_ = std::move(group);
            phase_ = Phase::story_movement;
            return;
        }
        if (events.type(i) == 7 && (events.condition(i) == 0 || events.condition(i) == 1))
        {
            auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
                {
                    return int(u.id) == events.event_word(i, 5) && !u.hostile();
                });
            if (role == events.units.end())
            {
                role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
                    {
                        return int(u.id) == events.event_word(i, 5);
                    });
            }
            s2ne::Track track;
            if (role == events.units.end())
            {
                continue;
            }
            if (!track.begin(*battle_, *role, { events.event_word(i, 7), events.event_word(i, 9) }, events.movement_class(*role)))
            {
                // 45DEE9 consumes the found role's record and returns1 even
                // when 45E107 cannot build a route; coordinates stay intact.
                event_ = i;
                line_ = 0;
                if (events.line_count(i))
                {
                    phase_ = Phase::flag_dialogue;
                    prepare();
                    return;
                }
                events.complete(i);
                dispatch_story();
                return;
            }
            story_movement_event_ = i;
            story_movement_unit_ = size_t(role - events.units.begin());
            story_movement_follow_ = events.condition(i) == 1;
            track.apply(*role);
            if (story_movement_follow_)
            {
                map_.center(role->x, role->y);
            }
            story_movement_ = std::move(track);
            phase_ = Phase::story_movement;
            return;
        }
        if (scripted_battle_return_ && events.type(i) == 6 && events.condition(i) == 0)
        {
            phase_ = *scripted_battle_return_;
            scripted_battle_return_.reset();
            dispatch_campaign();
            return;
        }
        if (events.type(i) == 6 && events.condition(i) == 1)
        {
            story_disappearance_event_ = i;
            story_disappearance_slot_ = 0;
            next_story_disappearance();
            return;
        }
        if (events.type(i) == 6 && (events.condition(i) == 2 || events.condition(i) == 3))
        {
            bool missing_arrival = false;
            if (events.condition(i) == 2)
            {
                for (unsigned offset : { 5u, 7u, 9u })
                {
                    const int id = events.event_word(i, offset);
                    missing_arrival |= id > 0 && std::ranges::none_of(events.units, [id](const auto& role)
                                           {
                                               return int(role.id) == id;
                                           });
                }
            }
            if (missing_arrival)
            {
                if (!campaign_scripted_roles_adapter_)
                {
                    set_campaign_blocker("Scripted arrival transaction unavailable");
                    return;
                }
                auto transaction = campaign_scripted_roles_adapter_(events, i);
                if (!transaction || transaction->events.stage != events.stage)
                {
                    set_campaign_blocker("Scripted arrival transaction rejected");
                    return;
                }
                auto prepared = *battle_;
                prepared.set_hostile_resources(transaction->events);
                if (transaction->commit) { transaction->commit(); }
                using std::swap;
                swap(events, transaction->events);
                swap(*battle_, prepared);
            }
            // DR 6D714/6D79C：按源军表顺序入场，按参数顺序退场；零参数不代表全军。
            const bool arriving = events.condition(i) == 2;
            for (auto& role : events.units)
            {
                bool selected = false;
                for (unsigned offset : { 5u, 7u, 9u })
                {
                    const int id = events.event_word(i, offset);
                    selected |= id > 0 && int(role.id) == id;
                }
                if (!selected) { continue; }
                if (arriving)
                {
                    role.status_flags = (role.status_flags | 0x80u) & ~0x20u;
                    role.first_turn = 1;
                    role.last_turn = 0;
                }
                else
                {
                    role.status_flags &= ~0x80u;
                }
            }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 19 || events.condition(i) == 20))
        {
            if (!begin_role_removal(i))
            {
                return;
            }
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 0 || events.condition(i) == 22 || events.condition(i) == 1 || events.condition(i) == 27 || events.condition(i) == 28 || events.condition(i) == 33))
        {
            if (!apply_scripted_control(i))
            {
                return;
            }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 11 && events.condition(i) == 9)
        {
            if (!begin_scripted_party_experience(i)) { set_campaign_blocker("Scripted party growth rejected"); }
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 25 || events.condition(i) == 29 || events.condition(i) == 31 || events.condition(i) == 36))
        {
            auto handled = original_death_state_handler(events, i);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return;
            }
            if (!handled.value()) { continue; }
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 8 && events.condition(i) == 8)
        {
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 12 && (events.condition(i) == 16 || events.condition(i) == 10 || events.condition(i) == 32))
        {
            auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
                {
                    return int(u.id) == events.event_word(i, 5);
                });
            if (role == events.units.end())
            {
                campaign_blocker_ = "Original story missing role for461110 event " + std::to_string(i);
                phase_ = Phase::campaign_blocked;
                return;
            }
            // 461149 returns success for condition>=10 on dead/inactive roles,
            // before mutation. 41BA1E still presents lines, then 41BA56 consumes it.
            if (!Campaign::living(*role))
            {
                event_ = i;
                line_ = 0;
                if (events.line_count(i))
                {
                    phase_ = Phase::flag_dialogue;
                    prepare();
                    return;
                }
                events.complete(i);
                dispatch_story();
                return;
            }
            if (events.condition(i) == 16)
            {
                role->direction = unsigned(events.event_word(i, 7)) & 3;
                role->movement_frame = 0;
                event_ = i;
                line_ = 0;
                if (events.line_count(i))
                {
                    phase_ = Phase::flag_dialogue;
                    prepare();
                    return;
                }
                events.complete(i);
                dispatch_story();
                return;
            }
            if (!campaign_)
            {
                campaign_.emplace(root_);
            }
            if (role->status_flags & 0x10)
            {
                campaign_blocker_ = "Original alternate appearance single animation440677 unavailable";
                phase_ = Phase::campaign_blocked;
                return;
            }
            unsigned action = unsigned(events.event_word(i, 7)), facing = unsigned(events.event_word(i, 9)) & 3;
            if (events.condition(i) == 32)
            {
                auto animation = events.try_script_attack_animation(*role);
                if (!animation)
                {
                    set_campaign_blocker(animation.error().message);
                    return;
                }
                if (!animation.value())
                {
                    event_ = i;
                    line_ = 0;
                    if (events.line_count(i))
                    {
                        phase_ = Phase::flag_dialogue;
                        prepare();
                        return;
                    }
                    events.complete(i);
                    dispatch_story();
                    return;
                }
                action = *animation.value();
                facing = unsigned(events.event_word(i, 7)) & 3;
            }
            auto frame_result = campaign_->try_animation_sequence_length(role->appearance, action * 4 + facing);
            if (!frame_result)
            {
                report_error(frame_result.error());
                campaign_blocker_ = frame_result.error().message;
                phase_ = Phase::campaign_blocked;
                return;
            }
            unsigned frames = frame_result.value();
            story_poses_ = { { size_t(role - events.units.begin()), frames, action, role->action_state } };
            story_turning_ = role->direction != facing;
            story_pose_elapsed_ = 0;
            story_animation_event_ = i;
            role->direction = facing;
            role->animation_action = story_turning_ ? 0 : action;
            role->movement_pose = true;
            role->movement_frame = 0;
            phase_ = Phase::story_animation;
            return;
        }
        if (events.type(i) == 8 && events.condition(i) == 7)
        {
            story_wait_event_ = i;
            story_wait_ms_ = unsigned(uint16_t(events.event_word(i, 5))) * 10;
            phase_ = Phase::story_wait;
            return;
        }
        if (events.type(i) == 9 && events.condition(i) == 0)
        {
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 8 && events.condition(i) == 0)
        {
            map_.center(events.event_word(i, 5), events.event_word(i, 7));
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        if (events.type(i) == 8 && (events.condition(i) == 9 || events.condition(i) == 10))
        {
            int x = events.event_word(i, 5), y = events.event_word(i, 7);
            if (events.condition(i) == 10)
            {
                const auto role = std::find_if(events.units.begin(), events.units.end(), [x](const auto& unit)
                    {
                        return int(unit.id) == x && !(unit.status_flags & 0x20) && (unit.status_flags & 0x80);
                    });
                if (role == events.units.end()) { continue; }
                x = role->x;
                y = role->y;
            }
            if (x < 0 || x >= int(map_.width) || y < 0 || y >= int(map_.height * 2))
            {
                set_campaign_blocker("Script camera target outside map");
                return;
            }
            script_camera_target_ = Battle::Point{ x, y };
            script_camera_presented_ = false;
            story_wait_event_ = i;
            story_wait_ms_ = 0;
            phase_ = Phase::story_wait;
            return;
        }
        if (events.type(i) == 8 && events.condition(i) == 4)
        {
            int x = events.event_word(i, 5), y = events.event_word(i, 7);
            if (x && !y)
            {
                auto* role = original_script_role(events, x);
                if (!role) { continue; }
                x = role->x;
                y = role->y;
            }
            // 4207A0定位后等待46C34D(100)，完成时才提交事件旗标。
            map_.center(x, y);
            story_wait_event_ = i;
            story_wait_ms_ = 1000;
            phase_ = Phase::story_wait;
            return;
        }
        if (events.type(i) == 8 && events.condition(i) == 3)
        {
            auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
                {
                    return int(u.id) == events.event_word(i, 5) && !(u.status_flags & 0x20) && (u.status_flags & 0x80);
                });
            if (role == events.units.end())
            {
                break;
            }
            map_.center(role->x, role->y);
            event_ = i;
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
        break;
    }
    if (battle_event)
    {
        set_campaign_blocker("Unsupported battle story event " + std::to_string(*battle_event));
        return;
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.flag_trigger(i) && events.condition(i) == 0)
        {
            event_ = i;
            line_ = 0;
            phase_ = Phase::choice;
            selection_ = 0;
            prepare();
            return;
        }
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.branch_trigger(i))
        {
            event_ = i;
            events.consume_branch(i);
            line_ = 0;
            if (events.line_count(i))
            {
                phase_ = Phase::branch;
                prepare();
                return;
            }
            events.complete(i);
            dispatch_story();
            return;
        }
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        int flag = events.event_word(i, 3);
        if (events.type(i) != 9 || flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
        {
            continue;
        }
        if (events.condition(i) != 6)
        {
            continue;
        }
        event_ = i;
        line_ = 0;
        if (events.line_count(i))
        {
            phase_ = Phase::flag_dialogue;
            prepare();
            return;
        }
        story_route_ = unsigned(events.event_word(i, 5));
        events.complete(i);
        phase_ = Phase::story_ready;
        return;
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        int flag = events.event_word(i, 3);
        if (!events.type(i) || flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
        {
            continue;
        }
        if (events.type(i) == 15 && (events.condition(i) == 0 || events.condition(i) == 3))
        {
            begin_story_animation(i);
            return;
        }
        if (auto predicate = original_role_predicate(events, i); predicate && !*predicate)
        {
            continue;
        }
        campaign_blocker_ = "Original story event " + std::to_string(i) + " opcode " + std::to_string(events.type(i)) + " condition " + std::to_string(events.condition(i)) + " requires native executor";
        if (events.type(i) == 15 && (events.condition(i) == 0 || events.condition(i) == 3))
        {
            auto group_result = Campaign::try_story_animation_group(events, i);
            if (!group_result)
            {
                report_error(group_result.error());
                campaign_blocker_ += group_result.error().message;
            }
            else
            {
                campaign_blocker_ += " 421B6F->454A96 grouped animation roles=" + std::to_string(group_result.value().roles.size());
            }
        }
        phase_ = Phase::campaign_blocked;
        return;
    }
    Events source = events;
    source.load_stage(events.stage);
    story_route_ = Campaign::completed_story_route(source, events, campaign().stage(events.stage).next);
    if (!story_route_ && events.s1_rules && events.stage == 52)
    {
        auto finale = Ending::create(root_, events, disc_);
        if (finale) { ending_.emplace(std::move(*finale.value())); }
        else
        {
            campaign_blocker_ = finale.error().message;
        }
        phase_ = Phase::campaign_blocked;
        return;
    }
    if (story_route_ && events.s1_rules)
    {
        auto stage = campaign().stage(events.stage);
        auto settlement = Campaign::plan(stage, { Campaign::Outcome::victory, 0 }, events.units);
        settlement.next = campaign().selected_route(events);
        auto staged = events;
        if (!campaign_reward_adapter_ || !campaign_reward_adapter_(staged, settlement))
        {
            campaign_blocker_ = "S1 story settlement could not be committed";
            phase_ = Phase::campaign_blocked;
            return;
        }
        events = std::move(staged);
        campaign_settled_ = true;
        story_route_ = settlement.next;
        phase_ = story_route_ ? Phase::story_ready : Phase::campaign_rewards;
        return;
    }
    if (story_route_)
    {
        phase_ = Phase::story_ready;
        return;
    }
    report_error(make_error("Original story stage has no supported continuation"));
    phase_ = Phase::story_ready;
}

auto Prologue::group(unsigned id) const -> size_t { return dword(pal_, 808 + (id - 1) * 8) - 56 - (id - 1); }

auto Prologue::try_sprite_offset(unsigned archive, unsigned index) const -> Result<size_t>
{
    size_t g = group(archive);
    if (index >= word(cel_, g))
    {
        return Result<size_t>::failure(make_error("Invalid dialogue sprite index"));
    }
    return Result<size_t>::success(g + dword(cel_, g + 2 + index * 8));
}

auto Prologue::sprite_offset(unsigned archive, unsigned index) const -> size_t { return try_sprite_offset(archive, index).value(); }

auto Prologue::sprite_validated(std::vector<uint8_t>& image, size_t p, bool typed, int left, int top, bool opaque_zero) const -> Result<bool>
{
    return draw_original_sprite(image, cel_, pal_, p, typed, left, top, opaque_zero ? ZeroRun::opaque : ZeroRun::transparent);
}

auto Prologue::try_sprite(std::vector<uint8_t>& image, size_t p, bool typed, int left, int top, bool opaque_zero) const -> Result<bool>
{
    return sprite_validated(image, p, typed, left, top, opaque_zero);
}

auto Prologue::sprite(std::vector<uint8_t>& image, size_t p, bool typed, int left, int top, bool opaque_zero) const -> void
{
    auto result = try_sprite(image, p, typed, left, top, opaque_zero);
    if (!result)
    {
        report_error(result.error());
    }
}

auto Prologue::try_prepare() -> Result<bool>
{
    auto loaded = events.try_line(event_, line_);
    if (!loaded)
    {
        return Result<bool>::failure(loaded.error());
    }
    auto dialogue = std::move(loaded).value();
    if (music_audio_ && dialogue.music_before > 0)
    {
        auto played = music_audio_(unsigned(dialogue.music_before));
        if (!played) { return played; }
    }
    dialogue_music_after_ = dialogue.music_after;
    std::vector<std::vector<Glyph>> candidatePages{ {} };
    auto oldTarget = dialogue_camera_target_;
    auto oldSubject = dialogue_camera_subject_;
    auto oldSteps = dialogue_visible_steps_;
    auto speaker = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
        {
            return unit.id == unsigned(dialogue.speaker);
        });
    dialogue_camera_target_.reset();
    dialogue_visible_steps_ = 0;
    if (speaker != events.units.end())
    {
        auto position = speaker;
        if ((speaker->status_flags & 0x20) || !(speaker->status_flags & 0x80))
        {
            position = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    return unit.hostile() == speaker->hostile();
                });
        }
        if (position != events.units.end() && map_.try_screen_position(position->x, position->y)
            && !map_.dialogue_visible(position->x, position->y))
        {
            dialogue_camera_subject_ = { position->x, position->y };
            dialogue_camera_target_ = map_.dialogue_camera(position->x, position->y);
        }
    }
    auto text = dialogue.text;
    unsigned color = 42, delay = message_delay_, wait_delay = message_delay_;
    bool default_delay = true, wait_default = true;
    int text_x = 0, text_y = 0;
    auto digit = [](unsigned c) -> int
    {
        if (c >= '0' && c <= '9')
        {
            return c - '0';
        }
        if (c >= 'A' && c <= 'F')
        {
            return c - 'A' + 10;
        }
        if (c >= 'a' && c <= 'f')
        {
            return c - 'a' + 10;
        }
        return -1;
    };
    auto hex = [&](size_t p)
    {
        return unsigned(digit(text[p]) * 16 + digit(text[p + 1]));
    };
    auto reject = [&](const char* message)
    {
        dialogue_camera_target_ = oldTarget;
        dialogue_camera_subject_ = oldSubject;
        dialogue_visible_steps_ = oldSteps;
        return Result<bool>::failure(make_error(message));
    };
    for (size_t p = 0; p < text.size();)
    {
        if (text[p] == '@' && p + 1 < text.size() && text[p + 1] == '@')
        {
            p += 2;
            while (p < text.size() && !(text[p] == '@' && p + 1 < text.size() && text[p + 1] == '@'))
            {
                if (text[p] == 'W')
                {
                    if (text.size() - p < 6 || digit(text[p + 1]) < 0 || digit(text[p + 2]) < 0)
                    {
                        return reject("Invalid original text control");
                    }
                    color = hex(p + 1);
                    p += 6;
                }
                else if (text[p] == 'D')
                {
                    if (text.size() - p < 3 || digit(text[p + 1]) < 0 || digit(text[p + 2]) < 0)
                    {
                        return reject("Invalid original text control");
                    }
                    delay = hex(p + 1);
                    default_delay = false;
                    p += 3;
                }
                else if (text[p] == 'R' && p + 1 < text.size())
                {
                    if (text[p + 1] == 'W')
                    {
                        color = 42;
                    }
                    else if (text[p + 1] == 'D')
                    {
                        delay = message_delay_;
                        default_delay = true;
                    }
                    p += 2;
                }
                else
                {
                    return reject("Unsupported original text control");
                }
            }
            if (p + 1 >= text.size())
            {
                return reject("Unterminated original text control");
            }
            p += 2;
            continue;
        }
        unsigned lead = text[p++];
        // 423C6E leaves '*' undrawn; 41D230 checks pagination after each character.
        if (lead == '*')
        {
            candidatePages.back().push_back({ {}, color, text_x, text_y, wait_delay, wait_default });
        }
        else

            if (lead <= 0x80)
        {
            candidatePages.back().push_back({ { uint8_t(std::max(lead, 30u)) }, color, text_x, text_y, wait_delay, wait_default });
            text_x += small_font_ ? 8 : 16;
        }
        else
        {
            if (p == text.size())
            {
                return reject("Truncated original glyph");
            }
            candidatePages.back().push_back({ { uint8_t(lead), text.at(p++) }, color, text_x, text_y, wait_delay, wait_default });
            text_x += small_font_ ? 16 : 24;
        }

        wait_delay = delay;
        wait_default = default_delay;
        if (p < text.size())
        {
            if (text_y >= 149 && text_x >= 432)
            {
                candidatePages.push_back({});
                text_x = text_y = 0;
            }
            else if (text_x >= 432 || (lead == '*' && text_x > 0))
            {
                text_x = 0;
                text_y += 25;
            }
        }
    }
    pages_ = std::move(candidatePages);
    page_ = 0;
    revealed_glyphs_ = 0;
    text_elapsed_ = 0;
    sync_event_flags();
    return Result<bool>::success(true);
}

auto Prologue::rollback_synchronous_death() -> void
{
    if (!synchronous_death_baseline_ && !script_hp_baseline_ && !damage_area_baseline_)
    {
        return;
    }
    if (teleport_) { rollback_teleport(); }
    pending_forced_action_.reset();
    while (!suspended_actions_.empty())
    {
        auto parent = std::move(suspended_actions_.back());
        suspended_actions_.pop_back();
        battle_->resume_scripted_action(*parent.battle);
        physical_death_baseline_ = std::move(parent.physical_baseline);
        physical_death_camera_ = parent.physical_camera;
    }
    if (script_visual_event_)
    {
        script_visual_event_.reset();
        skill88_visual_.reset();
        skill32_background_.clear();
        visual_slices_.clear();
        skill_audio_cues_.cancel();
    }
    if (synchronous_death_baseline_) { events = std::move(*synchronous_death_baseline_); }
    if (script_hp_baseline_) { events = std::move(*script_hp_baseline_); }
    script_hp_baseline_.reset();
    script_hp_death_.reset();
    suspended_deaths_.clear();
    forced_action_parent_.reset();
    scripted_action_event_.reset();
    starting_nested_death_ = false;
    skill94_death_commit_ = {};
    if (damage_area_baseline_)
    {
        events = std::move(*damage_area_baseline_);
        damage_area_baseline_.reset();
        damage_area_hidden_.clear();
        death_camera_baseline_ = damage_area_camera_;
    }
    synchronous_death_baseline_.reset();
    synchronous_death_return_ = {};
    synchronous_death_stack_.reset();
    story_movement_.reset();
    story_poses_.clear();
    story_animation_event_.reset();
    death_presentation_event_.reset();
    death_camera_wait_ms_ = 0;
    script_camera_target_.reset();
    if (death_map_baseline_)
    {
        map_ = std::move(*death_map_baseline_);
        death_map_baseline_.reset();
    }
    for (auto i = death_presentation_commits_.rbegin(); i != death_presentation_commits_.rend(); ++i) { (*i)(); }
    death_presentation_commits_.clear();
    if (death_battle_baseline_)
    {
        *battle_ = std::move(*death_battle_baseline_);
        death_battle_baseline_.reset();
    }
    if (damage_area_map_baseline_)
    {
        map_ = std::move(*damage_area_map_baseline_);
        damage_area_map_baseline_.reset();
    }
    if (damage_area_battle_baseline_)
    {
        *battle_ = std::move(*damage_area_battle_baseline_);
        damage_area_battle_baseline_.reset();
    }
    if (damage_area_rollback_)
    {
        auto rollback = std::move(damage_area_rollback_);
        damage_area_rollback_ = {};
        rollback();
    }
    if (script_hp_map_baseline_)
    {
        map_ = std::move(*script_hp_map_baseline_);
        script_hp_map_baseline_.reset();
    }
    if (script_hp_battle_baseline_)
    {
        *battle_ = std::move(*script_hp_battle_baseline_);
        script_hp_battle_baseline_.reset();
    }
    evacuation_ = Evacuation{};
    death_location_.reset();
    if (death_camera_baseline_)
    {
        map_.camera_x = death_camera_baseline_->first;
        map_.camera_y = death_camera_baseline_->second;
        death_camera_baseline_.reset();
    }
    phase_ = Phase::battle;
    battle_->lock_skill94_death(false);
    sync_event_flags();
    if (physical_death_baseline_) { battle_->rollback_physical_exchange(events.units); }
}

auto Prologue::prepare() -> bool
{
    auto result = try_prepare();
    if (result)
    {
        return true;
    }
    rollback_synchronous_death();
    report_error(result.error());
    campaign_blocker_ = result.error().message;
    if (phase_ != Phase::battle)
    {
        phase_ = Phase::campaign_blocked;
    }
    return false;
}

auto Prologue::enter_stage_battle() -> void
{
    if (!deployment_completed_ && !events.deployment_slots().empty())
    {
        deployment_requested_ = true;
        return;
    }
    auto stagedEvents = events;
    auto adjusted = stagedEvents.try_adjust_battle_entry_stats();
    if (!adjusted)
    {
        report_error(adjusted.error());
        campaign_blocker_ = adjusted.error().message;
        phase_ = Phase::campaign_blocked;
        return;
    }
    auto stagedBattle = Battle::try_load(root_, events.map_id, disc_);
    if (!stagedBattle)
    {
        report_error(stagedBattle.error());
        campaign_blocker_ = stagedBattle.error().message;
        phase_ = Phase::campaign_blocked;
        return;
    }
    auto stagedMap = map_;
    stagedMap.set_dynamic_object_chains({});
    stagedMap.set_event_flags(events.flags);
    stagedMap.set_dynamic_object_chains(events.dynamic_object_chains);
    auto loaded = stagedMap.try_load(events.map_id);
    if (!loaded)
    {
        report_error(loaded.error());
        campaign_blocker_ = loaded.error().message;
        phase_ = Phase::campaign_blocked;
        return;
    }
    events = std::move(stagedEvents);
    battle_.emplace(std::move(stagedBattle).value());
    map_ = std::move(stagedMap);
    battle_->enable_movement_animation();
    if (presentation_driven_) { battle_->enable_movement_presentation(); }
    connect_combat_progression();
    for (unsigned y = 0; y < map_.height * 2; ++y)
    {
        for (unsigned x = 0; x < map_.width - (y & 1); ++x)
        {
            if (!map_.object_at(int(x), int(y)))
            {
                battle_->clear_runtime_object({ int(x), int(y) });
            }
        }
    }
    if (auto request = Campaign::save_request(Campaign::SavePoint::before_battle, 0, 1))
    {
        autosave_requests_.push_back(*request);
    }
    phase_ = Phase::battle_intro;
    intro_elapsed_ = 0;
    banner_presentation_.reset();
}

auto Prologue::prepare_briefing() -> void
{
    briefing_background_.clear();
    const auto background_path = root_ / "texture" / "briefing" / (std::to_string(events.stage) + ".png");
    if (std::filesystem::exists(background_path))
    {
        auto loaded = TextureResources::load_file(background_path);
        if (!loaded) { fatal(loaded.error()); }
        if (loaded.value().width != 640 || loaded.value().height != 480) { fatal("Invalid briefing background dimensions"); }
        briefing_background_ = std::move(loaded).value().pixels;
    }
    briefing_page_.clear();
    briefing_visible_ = briefing_elapsed_ = 0;
    briefing_presented_ = false;
    if (travel_map_)
    {
        unsigned row = 0, units = 0;
        while (briefing_offset_ < events.briefing.size())
        {
            const auto c = events.briefing.at(briefing_offset_++);
            if (!c || c == 10)
            {
                briefing_offset_ = events.briefing.size();
                break;
            }
            briefing_page_.push_back(c);
            if (c > 128 && briefing_offset_ < events.briefing.size())
            {
                briefing_page_.push_back(events.briefing.at(briefing_offset_++));
                units += 2;
            }
            else
            {
                ++units;
            }
            if (c == '*' || units >= 40)
            {
                units = 0;
                if (++row == 9) { break; }
            }
        }
        return;
    }
    size_t end = std::min(events.briefing.size(), briefing_offset_ + 400);
    while (briefing_offset_ < end)
    {
        unsigned c = events.briefing.at(briefing_offset_++);
        briefing_page_.push_back(uint8_t(c));
        if (c > 0x80)
        {
            briefing_page_.push_back(events.briefing.at(briefing_offset_++));
        }
    }
}

auto Prologue::start_prestrike_dialogue(size_t attacker, size_t defender) -> bool
{
    if ((!in_battle() && !computer_actions()) || !script_queue_.empty() || growth_active() || prestrike_presentation_) { return false; }
    const auto& source = events.units.at(attacker);
    auto& target = events.units.at(defender);
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.type(i) != Events::s1_prestrike_dialogue || unsigned(events.event_word(i, 3)) != target.id || unsigned(events.event_word(i, 5)) != source.id) { continue; }
        if (!events.line_count(i)) { return false; }
        prestrike_presentation_ = PrestrikePresentation{ defender, target.direction, target.animation_action, { map_.camera_x, map_.camera_y } };
        target.direction = Battle::facing({ target.x, target.y }, { source.x, source.y }, target.direction);
        target.animation_action = 0;
        map_.center(target.x, target.y);
        script_queue_.push_back(i);
        start_campaign_script();
        if (phase_ == Phase::campaign_dialogue) { return true; }
        restore_prestrike_presentation();
        return phase_ == Phase::campaign_blocked;
    }
    return false;
}

auto Prologue::restore_prestrike_presentation() -> void
{
    const auto saved = *prestrike_presentation_;
    prestrike_presentation_.reset();
    auto& defender = events.units.at(saved.defender);
    defender.direction = saved.direction;
    defender.animation_action = saved.action;
    std::tie(map_.camera_x, map_.camera_y) = saved.camera;
    dialogue_camera_target_.reset();
}

auto Prologue::start_campaign_script() -> bool
{
    if (growth_active()) { return false; }
    if (script_queue_.empty())
    {
        return false;
    }
    script_return_ = phase_;
    event_ = script_queue_.front();
    script_queue_.pop_front();
    line_ = 0;
    if (!events.line_count(event_))
    {
        events.complete(event_);
        return start_campaign_script();
    }
    phase_ = Phase::campaign_dialogue;
    prepare();
    return true;
}

auto Prologue::prepare_campaign_transaction_pose() -> bool
{
    if (growth_active() || !battle_ || battle_->animating_movement() || battle_->combat_feedback_active())
    {
        return false;
    }
    // Script callbacks capture raw state before the controller's next idle-pose tick.
    for (auto& unit : events.units)
    {
        unit.animation_action = 0;
        unit.movement_frame = 0;
        unit.movement_pose = false;
    }
    return true;
}

auto Prologue::begin_role_removal(size_t event) -> bool
{
    auto role = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
        {
            return int(u.id) == events.event_word(event, 5);
        });
    if (role == events.units.end())
    {
        campaign_blocker_ = "Original461110 removal role missing";
        phase_ = Phase::campaign_blocked;
        return false;
    }
    if ((role->status_flags & 0x20) || !(role->status_flags & 0x80))
    {
        events.complete(event);
        dispatch_story();
        return true;
    }
    if (!map_.begin_disappearance(events.units, unsigned(role - events.units.begin()), 1, animation_elapsed_))
    {
        campaign_blocker_ = "Original452DF3 disappearance unavailable";
        phase_ = Phase::campaign_blocked;
        return false;
    }
    story_disappearance_event_ = event;
    story_disappearance_unit_ = size_t(role - events.units.begin());
    role_removal_pending_ = true;
    map_.center(role->x, role->y);
    phase_ = Phase::story_disappearance;
    return true;
}

auto Prologue::apply_scripted_control(size_t event) -> bool
{
    if (!prepare_campaign_transaction_pose())
    {
        return false;
    }
    if (!campaign_scripted_roles_adapter_)
    {
        campaign_blocker_ = "Original461110 control transaction unavailable";
        phase_ = Phase::campaign_blocked;
        return false;
    }
    auto transaction = campaign_scripted_roles_adapter_(events, event);
    if (!transaction || transaction->events.stage != events.stage)
    {
        campaign_blocker_ = "Original461110 control transaction rejected";
        phase_ = Phase::campaign_blocked;
        return false;
    }
    auto prepared = *battle_;
    prepared.set_hostile_resources(transaction->events);
    if (transaction->commit)
    {
        transaction->commit();
    }
    using std::swap;
    swap(events, transaction->events);
    swap(*battle_, prepared);
    return true;
}

auto Prologue::dispatch_original_flag_operations() -> bool
{
    if (events.s1_rules && events.stage == 1 && phase_ == Phase::campaign_rewards)
    {
        for (size_t i = 0; i < events.event_count(); ++i)
        {
            if (events.type(i) != Events::s1_postbattle_dialogue) { continue; }
            const unsigned required = events.flag(i);
            if (!(required >= 1 && required <= 20 && events.flags[required - 1] == 1)) { continue; }
            script_queue_.push_back(i);
            return start_campaign_script();
        }
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        unsigned type = events.type(i);
        if (type == 19 && events.condition(i) == 0)
        {
            if (!battle_->visited_script_marker(unsigned(events.event_word(i, 3)))) { continue; }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        if (auto contact = Campaign::contact_predicate(events, *battle_, i))
        {
            if (!*contact) { continue; }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        if (type == 21)
        {
            const int gate = events.event_word(i, 3);
            if (gate < 1 || gate > 80 || !events.flags[size_t(gate - 1)]) { continue; }
            auto handled = begin_death_presentation(events, i, false);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return true;
            }
            if (!handled.value()) { continue; }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        // 原41B9A3按记录顺序执行；先提交无对白旗标链，再处理后面的选择。
        if (auto predicate = original_flag_predicate(events, i))
        {
            if (!*predicate)
            {
                continue;
            }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        if (type != 6 && type != 7 && type != 8 && type != 10 && type != 11 && type != 12 && type != 13 && type != 14 && type != 18 && type != 20)
        {
            continue;
        }
        int flag = events.event_word(i, 3);
        if (flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
        {
            continue;
        }
        int condition = events.event_word(i, 1), subject = events.event_word(i, 5);
        if (type == 12 && (condition == 41 || condition == 42))
        {
            auto handled = begin_death_presentation(events, i, false);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return true;
            }
            if (!handled.value()) { continue; }
            if (scripted_action_event_) { return true; }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        if (type == 20 || (type == 13 && (condition == 5 || condition == 6)))
        {
            auto handled = original_death_state_handler(events, i);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return true;
            }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        if (type == 18)
        {
            if (condition != 0)
            {
                campaign_blocker_ = "Unsupported carried-item transfer condition";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            Events::Unit* source = nullptr;
            bool receiver = false;
            for (bool hostile : { false, true })
            {
                for (auto& unit : events.units)
                {
                    if (unit.hostile() != hostile || !(unit.status_flags & 0x80) || (unit.status_flags & 0x20)) { continue; }
                    if (!source && int(unit.id) == events.event_word(i, 7)) { source = &unit; }
                    if (!hostile && int(unit.id) == events.event_word(i, 9)) { receiver = true; }
                }
            }
            if (!source || !receiver) { continue; }
            if (!source->carried_items)
            {
                campaign_blocker_ = "Carried-item transfer inventory unavailable";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            if (std::find(source->carried_items->begin(), source->carried_items->end(), subject) == source->carried_items->end()) { continue; }
        }
        if ((type == 12 && (condition == 10 || condition == 16 || condition == 32)) || (type == 8 && (condition == 0 || condition == 4 || condition == 7 || condition == 9 || condition == 10 || condition == 11)) || (type == 6 && condition == 1))
        {
            scripted_battle_return_ = phase_;
            dispatch_story(i);
            return true;
        }
        if (type == 11 && (condition == 8 || condition == 9))
        {
            if (!begin_scripted_party_experience(i))
            {
                campaign_blocker_ = "Original462CB7 scripted party growth rejected";
                phase_ = Phase::campaign_blocked;
            }
            return true;
        }
        if (auto predicate = original_role_predicate(events, i))
        {
            if (!*predicate)
            {
                continue;
            }
            if (events.line_count(i))
            {
                script_queue_.push_back(i);
                return start_campaign_script();
            }
            events.complete(i);
            return dispatch_original_flag_operations();
        }
        auto found = std::find_if(events.units.begin(), events.units.end(), [&](const auto& u)
            {
                return int(u.id) == subject && Campaign::living(u);
            });
        if (type == 10 && condition == 0)
        {
            if (!apply_scripted_control(i)) { return true; }
        }
        else if (type == 12 && condition == 40)
        {
            scripted_battle_return_ = phase_;
            auto begun = begin_scripted_role_movement(events, i, false);
            if (!begun)
            {
                set_campaign_blocker(begun.error().message);
                return true;
            }
            if (!begun.value())
            {
                scripted_battle_return_.reset();
                continue;
            }
            return true;
        }
        else if (type == 12 && (condition == 34 || condition == 35 || condition == 37 || condition == 38))
        {
            scripted_battle_return_ = phase_;
            auto begun = begin_scripted_hp(events, i, false);
            if (!begun)
            {
                set_campaign_blocker(begun.error().message);
                return true;
            }
            if (!begun.value())
            {
                scripted_battle_return_.reset();
                continue;
            }
            return true;
        }
        else if (type == 12 && (condition == 25 || condition == 29 || condition == 31 || condition == 36))
        {
            auto handled = original_death_state_handler(events, i);
            if (!handled)
            {
                set_campaign_blocker(handled.error().message);
                return true;
            }
            if (!handled.value()) { continue; }
        }
        else if (type == 12 && (condition == 19 || condition == 20))
        {
            scripted_battle_return_ = phase_;
            begin_role_removal(i);
            return true;
        }
        else if (type == 12 && (condition == 22 || condition == 1 || condition == 27 || condition == 28 || condition == 33))
        {
            if (!apply_scripted_control(i))
            {
                return phase_ == Phase::campaign_blocked;
            }
        }
        else if (type == 12 && condition == 0)
        {
            if (!prepare_campaign_transaction_pose())
            {
                return false;
            }
            if (!campaign_scripted_roles_adapter_)
            {
                campaign_blocker_ = "Original461215 role reset transaction unavailable";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            auto transaction = campaign_scripted_roles_adapter_(events, i);
            if (!transaction || transaction->events.stage != events.stage)
            {
                campaign_blocker_ = "Original461215 role reset transaction rejected";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            auto prepared = *battle_;
            prepared.set_hostile_resources(transaction->events);
            if (transaction->commit)
            {
                transaction->commit();
            }
            using std::swap;
            swap(events, transaction->events);
            swap(*battle_, prepared);
        }
        else if ((type == 6 || type == 18) && condition == 0)
        {
            if (!prepare_campaign_transaction_pose())
            {
                return false;
            }
            if (!campaign_scripted_roles_adapter_)
            {
                campaign_blocker_ = "Original opcode6 source-role transaction unavailable 42012F";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            auto transaction = campaign_scripted_roles_adapter_(events, i);
            if (!transaction || transaction->events.stage != events.stage)
            {
                campaign_blocker_ = "Original opcode6 source-role transaction rejected";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            auto prepared = *battle_;
            prepared.set_hostile_resources(transaction->events);
            if (transaction->commit)
            {
                transaction->commit();
            }
            using std::swap;
            swap(events, transaction->events);
            swap(*battle_, prepared);
        }
        else if (type == 11 && (condition == 11 || condition == 12))
        {
            if (!events.campaign_currencies)
            {
                campaign_blocker_ = "Original campaign currency baseline unavailable";
                phase_ = Phase::campaign_blocked;
                return true;
            }
            (void)original_currency_handler(events, i);
        }
        else if (type == 14)
        {
            if (condition == 0 && found != events.units.end())
            {
                int other = events.event_word(i, 7);
                if (other < 1 || other > 40)
                {
                    continue;
                }
                auto& value = found->relationships[size_t(other - 1)];
                value = std::clamp(value + events.event_word(i, 9), -128, 127);
            }
            else if (condition == 1 && subject >= 1 && subject <= 40)
            {
                for (auto& u : events.units)
                {
                    if (!u.hostile() && u.persistent_role6 == 0 && !(u.status_flags & 0x40))
                    {
                        auto& value = u.relationships[size_t(subject - 1)];
                        value = std::clamp(value + events.event_word(i, 7), -128, 127);
                    }
                }
            }
            else
            {
                continue;
            }
        }
        else if (found == events.units.end())
        {
            continue;
        }
        else if (type == 8 && condition == 3) { map_.center(found->x, found->y); }
        else if (type == 12 && condition == 16) { found->direction = unsigned(events.event_word(i, 7)) & 3; }
        else if (type == 7 && condition == 0)
        {
            s2ne::Track track;
            if (track.begin(*battle_, *found, { events.event_word(i, 7), events.event_word(i, 9) }, events.movement_class(*found)))
            {
                scripted_battle_return_ = phase_;
                story_movement_event_ = i;
                story_movement_unit_ = size_t(found - events.units.begin());
                story_movement_follow_ = false;
                track.apply(*found);
                story_movement_ = std::move(track);
                phase_ = Phase::story_movement;
                return true;
            }
            // 45E0F5 returns success for the matched record after route failure.
        }
        else
        {
            continue;
        }
        if (events.line_count(i))
        {
            script_queue_.push_back(i);
            return start_campaign_script();
        }
        events.complete(i);
        return dispatch_original_flag_operations();
    }
    return false;
}

auto Prologue::begin_scripted_party_experience(size_t event, size_t cursor) -> bool
{
    if (growth_active()) { return false; }
    for (; cursor < events.units.size(); ++cursor)
    {
        const auto& unit = events.units[cursor];
        // 原462CB7模式0：主军身份且80h置位；死亡者也先加WORD经验。
        if (unit.hostile() || unit.persistent_role6 != 0) { continue; }
        if (events.condition(event) == 9)
        {
            if ((unit.status_flags & 0x20) || (!(unit.status_flags & 0x80) && (unit.status_flags & 0x40))) { continue; }
        }
        else if (!(unit.status_flags & 0x80)) { continue; }
        auto candidate = unit;
        candidate.experience = uint16_t(candidate.experience + events.event_word(event, 5));
        std::optional<Progression::PendingGrowth> pending;
        uint32_t seconds{};
        battle_->mutate_random([&](RandomStream& random, uint32_t now)
            {
                pending.emplace(candidate, random);
                seconds = now;
                return true;
            });
        return begin_reward_growth(std::move(*pending), seconds, [this, event, cursor](bool committed)
            {
                if (!committed)
                {
                    set_campaign_blocker("Original462CB7 scripted growth cancelled");
                    return;
                }
                events.units[cursor] = reward_growth().unit();
                battle_->mutate_random([&](RandomStream& random, uint32_t)
                    {
                        random.restore(reward_growth().random().state());
                        return true;
                    });
                if (!begin_scripted_party_experience(event, cursor + 1))
                {
                    set_campaign_blocker("Original462CB7 scripted growth continuation rejected");
                }
            });
    }
    if (synchronous_death_active())
    {
        death_presentation_presented_ = true;
        return true;
    }
    if (events.line_count(event))
    {
        if (story_stage())
        {
            event_ = event;
            line_ = 0;
            phase_ = Phase::flag_dialogue;
            prepare();
        }
        else
        {
            script_queue_.push_back(event);
            return start_campaign_script();
        }
        return true;
    }
    events.complete(event);
    if (story_stage()) { dispatch_story(); }
    else
    {
        dispatch_campaign();
    }
    return true;
}

auto Prologue::dispatch_campaign(bool verify_victory) -> bool
{
    if (growth_active() || !battle_ || battle_->animating_movement() || battle_->combat_feedback_active())
    {
        return false;
    }
    if (campaign_arrival_adapter_ && arrivals_turn_ != battle_->turn())
    {
        if (!prepare_campaign_transaction_pose())
        {
            return false;
        }
        auto transaction = campaign_arrival_adapter_(events, battle_->turn());
        if (!transaction)
        {
            campaign_blocker_ = "Original arrival transaction unavailable";
            phase_ = Phase::campaign_blocked;
            return true;
        }
        if (transaction->events.stage != events.stage)
        {
            report_error(make_error("Arrival changed campaign stage"));
            return false;
        }
        auto staged_battle = *battle_;
        staged_battle.set_hostile_resources(transaction->events);
        if (transaction->commit)
        {
            transaction->commit();
        }
        using std::swap;
        swap(events, transaction->events);
        swap(*battle_, staged_battle);
        arrivals_turn_ = battle_->turn();
    }
    if (!script_queue_.empty())
    {
        return start_campaign_script();
    }
    battle_->settle_object_flags(events);
    if (dispatch_original_flag_operations()) { return true; }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.flag_trigger(i) && events.condition(i) == 0)
        {
            campaign_choice_ = true;
            campaign_choice_return_ = phase_;
            event_ = i;
            line_ = 0;
            selection_ = 0;
            phase_ = Phase::choice;
            prepare();
            return true;
        }
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.turn_trigger(i, battle_->turn())) { script_queue_.push_back(i); }
    }
    if (!script_queue_.empty())
    {
        return start_campaign_script();
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        int flag = events.event_word(i, 3);
        if (events.type(i) == 16 && (events.condition(i) == 0 || events.condition(i) == 4) && flag >= 1 && flag <= 80 && events.flags[size_t(flag - 1)])
        {
            dispatch_story();
            return true;
        }
    }
    battle_->settle_object_flags(events);
    if (dispatch_original_flag_operations())
    {
        return true;
    }
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        int flag = events.event_word(i, 3);
        if (flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
        {
            continue;
        }
        if (dispatch_sound_event(i)) { return true; }
        bool visible_script = (events.type(i) == 12 && (events.condition(i) == 10 || events.condition(i) == 16 || events.condition(i) == 1 || events.condition(i) == 30 || events.condition(i) == 32 || events.condition(i) == 39)) || (events.type(i) == 8 && (events.condition(i) == 0 || events.condition(i) == 4 || events.condition(i) == 7 || events.condition(i) == 9 || events.condition(i) == 10 || events.condition(i) == 11)) || (events.type(i) == 6 && events.condition(i) >= 1 && events.condition(i) <= 3);
        if (!visible_script)
        {
            continue;
        }
        scripted_battle_return_ = phase_;
        // Enter the shared original executor; its completion returns here.
        dispatch_story(i);
        return true;
    }

    for (size_t i = 0; i < events.event_count(); ++i)
    {
        if (events.type(i) != 9)
        {
            continue;
        }
        int flag = events.event_word(i, 3), condition = events.event_word(i, 1);
        if (flag < 1 || flag > 80 || !events.flags[size_t(flag - 1)])
        {
            continue;
        }
        bool ready = condition == 0 || condition == 6;
        std::vector<int> operands;
        if (condition == 1 || condition == 2)
        {
            ready = true;
            for (unsigned off : { 5u, 7u, 9u })
            {
                int f = events.event_word(i, off);
                if (f >= 1 && f <= 80)
                {
                    operands.push_back(f);
                    if (!events.flags[size_t(f - 1)])
                    {
                        ready = false;
                    }
                }
            }
            if (operands.empty())
            {
                ready = false;
            }
        }
        if (!ready)
        {
            continue;
        }
        if (condition == 2)
        {
            for (int f : operands)
            {
                events.flags[size_t(f - 1)] = 0;
            }
        }
        if (!events.line_count(i))
        {
            // 420DC3 的无对白路由也必须先写入 4F7CE0，再消耗事件。
            if (condition == 6) { events.script_route = events.event_word(i, 5); }
            events.complete(i);
            return dispatch_campaign();
        }
        script_queue_.push_back(i);
        return start_campaign_script();
    }
    if (dispatch_original_flag_operations())
    {
        return true;
    }
    if (campaign_decision_)
    {
        battle_->clear_script_markers();
        return false;
    }
    if (finish_confirmation_)
    {
        battle_->clear_script_markers();
        return false;
    }
    if (!campaign_)
    {
        campaign_.emplace(root_);
    }
    const auto current_stage = campaign_->stage(events.stage);
    if (events.s1_rules && current_stage.side && !s1_side_discovered_)
    {
        // DOS 25EF8：普通我方单位走到特殊格 FF 后，本关胜利才询问是否去支线。
        s1_side_discovered_ = std::any_of(events.units.begin(), events.units.end(), [&](const auto& unit)
            {
                return !unit.hostile() && unit.behavior == 0 && unit.present(battle_->turn())
                    && campaign_->s1_side_cell(events.map_id, unit.x, unit.y);
            });
    }
    std::vector<Events::Unit> allies, enemies;
    for (const auto& u : events.units)
    {
        if (u.first_turn > int(battle_->turn()))
        {
            continue;
        }
        (u.hostile() ? enemies : allies).push_back(u);
    }
    Campaign::Runtime runtime;
    // 4384FE检查4F7CD0游戏模式，不是关卡头的战斗／剧情类型。
    runtime.mode = 0;
    runtime.turn = battle_->turn();
    runtime.forced_victory = events.flags[3] != 0;
    runtime.forced_defeat = events.flags[4] != 0;
    runtime.special_condition = [&](int condition)
    {
        return condition == 31 && events.flags[0] && campaign_->protagonist_at_exit(events);
    };
    auto decision = Campaign::evaluate(current_stage, allies, enemies, runtime);
    if (verify_victory) { decision = { Campaign::Outcome::victory, 1 }; }
    if (decision.outcome == Campaign::Outcome::pending)
    {
        battle_->clear_script_markers();
        return false;
    }
    // The visible track is drained, but its controller may retain a last
    // movement frame. Settle presentation without scheduling another action.
    for (auto& unit : events.units)
    {
        unit.animation_action = 0;
        unit.movement_frame = 0;
        unit.movement_pose = false;
    }
    // 41BC44 dispatches only type2 records matching the victory group;
    // unselected choices and dormant flag operations remain unconsumed.
    campaign_decision_ = decision;
    if (decision.outcome == Campaign::Outcome::defeat)
    {
        auto pal = read_resource(root_ / "SUPERSP.PAL");
        auto bin = read_shared_resource(root_ / "SUPERSP.BIN");
        auto cel = read_shared_resource(root_ / "SUPERSP.CEL");
        if (!pal || !bin || !cel)
        {
            report_error(make_error("Original defeat resources unavailable"));
            return false;
        }
        ResourceReader p(pal.value()), b(bin.value()), c(cel.value());
        size_t config = p.number(920, 4) - 20;
        config += 2 + 4 * size_t(b.number(config));
        config += 2 + b.number(config);
        config += 2;
        unsigned id = b.number(config + 0xFD, 1);
        size_t base = p.number(808, 4) - 56;
        if (!id || id > c.number(base))
        {
            report_error(make_error("Invalid original defeat animation index"));
            return false;
        }
        size_t entry = base + c.number(base + 2 + (id - 1) * 8, 4);
        unsigned count = c.number(entry), width = c.number(entry + 6), height = c.number(entry + 8);
        if (!p || !b || !c || c.number(entry + 10) || c.number(entry + 12))
        {
            report_error(make_error("Unsupported defeat animation layout"));
            return false;
        }
        std::vector<Skill32Visual::Frame> frames;
        size_t data = entry + 16 + count * 8;
        for (unsigned i = 0; i < count; ++i)
        {
            size_t offset = data + c.number(entry + 16 + i * 8, 4), length = c.number(entry + 20 + i * 8, 4);
            if (!c.extent(offset, length))
            {
                report_error(c.error());
                return false;
            }
            auto decoded = Skill32Visual::try_decode({ cel.value().begin() + offset, cel.value().begin() + offset + length }, width, height);
            if (!decoded)
            {
                report_error(decoded.error());
                return false;
            }
            frames.push_back(std::move(decoded).value());
        }
        defeat_frames_ = std::move(frames);
        defeat_interval_ = c.number(entry + 14) * 10;
        defeat_frame_ = defeat_clock_ = 0;
        defeat_presented_ = false;
        phase_ = Phase::campaign_defeat;
        return true;
    }
    for (size_t i : Campaign::victory_events(events, decision.group))
    {
        script_queue_.push_back(i);
    }
    if (!script_queue_.empty())
    {
        if (start_campaign_script())
        {
            script_return_ = Phase::campaign_rewards;
        }
        else
        {
            phase_ = Phase::campaign_rewards;
            dispatch_original_flag_operations();
        }
    }
    else
    {
        phase_ = Phase::campaign_rewards;
        dispatch_original_flag_operations();
    }
    return true;
}

auto Prologue::interbattle_random(const std::function<bool(RandomStream&, uint32_t)>& transaction) -> bool { return battle_ && battle_->mutate_random(transaction); }

auto Prologue::battle() -> Battle&
{
    if (!battle_)
    {
        fatal(make_error("No active battle: invalid reference access"));
    }
    return *battle_;
}

auto Prologue::battle() const -> const Battle&
{
    if (!battle_)
    {
        fatal(make_error("No active battle: invalid reference access"));
    }
    return *battle_;
}

auto Prologue::reconnect_battle_callbacks() -> void { connect_combat_progression(); }

auto Prologue::queue_original_death(std::vector<Events::Unit>& units, size_t actor, size_t target) -> void
{
    if (target >= units.size() || units[target].hp > 0)
    {
        report_error(make_error("Invalid original death notification"));
        return;
    }
    for (unsigned condition : { 3u, 2u })
    {
        for (size_t i = 0; i < events.event_count(); ++i)
        {
            if (events.type(i) != 3 || events.condition(i) != condition || events.event_word(i, 3) != int(units[target].id))
            {
                continue;
            }
            if (condition == 3 && (actor >= units.size() || events.event_word(i, 5) != int(units[actor].id)))
            {
                continue;
            }
            if (std::find(script_queue_.begin(), script_queue_.end(), i) == script_queue_.end())
            {
                script_queue_.push_back(i);
            }
            if (condition == 2)
            {
                unsigned f = events.completion_flag(i);
                if (f >= 1 && f <= 80)
                {
                    events.flags[f - 1] = 1;
                }
            }
        }
    }
    units[target].status_flags |= 0x20;
}

auto Prologue::ending_active() const -> bool { return ending_.has_value(); }

auto Prologue::begin_temporary_text(unsigned background, unsigned text, unsigned music, size_t event) -> Result<bool>
{
    if (temporary_text_ || !music_audio_) { return Result<bool>::failure(make_error("Original temporary text is busy or has no music adapter")); }
    ScrollText candidate(root_, background, text, disc_);
    auto played = music_audio_(0);
    if (played) { played = music_audio_(music); }
    if (!played)
    {
        auto restored = music_audio_(current_script_music_);
        if (!restored) { return restored; }
        return played;
    }
    temporary_restore_music_ = current_script_music_;
    temporary_event_ = event;
    temporary_text_.emplace(std::move(candidate));
    return Result<bool>::success(true);
}

auto Prologue::dispatch_sound_event(size_t i) -> bool
{
    if (events.type(i) != 13) { return false; }
    if (events.condition(i) == 4)
    {
        if (temporary_movie_) { return true; }
        auto loaded = Flic::try_from_disc(root_, unsigned(events.event_word(i, 5)), disc_);
        if (!loaded) { fatal(loaded.error()); }
        temporary_movie_ = std::move(loaded).value();
        auto first = temporary_movie_->try_next(temporary_movie_frame_);
        if (!first) { fatal(first.error()); }
        if (!first.value()) { fatal("Empty script movie"); }
        temporary_movie_elapsed_ = 0;
        temporary_movie_event_ = i;
        event_ = i;
        return true;
    }
    if (events.condition(i) == 3)
    {
        if (temporary_text_) { return true; }
        if (!music_audio_) { return false; }
        auto played = begin_temporary_text(unsigned(events.event_word(i, 5)), unsigned(events.event_word(i, 7)), unsigned(events.event_word(i, 9)), i);
        if (!played) { fatal(played.error()); }
        event_ = i;
        return true;
    }
    if (events.condition(i) == 2 && music_audio_)
    {
        auto played = music_audio_(unsigned(events.event_word(i, 5)));
        if (!played)
        {
            report_error(played.error());
            return false;
        }
        current_script_music_ = unsigned(events.event_word(i, 5));
    }
    else
    {
        if (events.condition(i) != 1) { return false; }
        const int sound = events.event_word(i, 5);
        if (!stop_effect_audio_ || !script_effect_audio_) { return false; }
        auto result = original_script_sound(sound, script_effect_audio_, stop_effect_audio_);
        if (!result)
        {
            report_error(result.error());
            return false;
        }
    }
    if (events.line_count(i))
    {
        if (battle_ && !story_stage())
        {
            script_queue_.push_back(i);
            return start_campaign_script();
        }
        event_ = i;
        line_ = 0;
        phase_ = Phase::flag_dialogue;
        prepare();
        return true;
    }
    events.complete(i);
    return true;
}

auto Prologue::set_script_effect_audio(AniAudio::Play play, AniAudio::Stop stop) -> void
{
    script_effect_audio_ = std::move(play);
    stop_effect_audio_ = std::move(stop);
}

auto Prologue::set_music_audio(AniAudio::Music play, AniAudio::Music midi) -> void
{
    bool initial = !music_audio_;
    music_audio_ = std::move(play);
    if (initial) { current_script_music_ = events.stage_music; }
    midi_audio_ = std::move(midi);
    if (initial && music_audio_ && !pages_.empty() && event_ < events.event_count())
    {
        auto line = events.try_line(event_, line_);
        if (line && line.value().music_before > 0)
        {
            auto played = music_audio_(unsigned(line.value().music_before));
            if (!played) { report_error(played.error()); }
        }
    }
}

auto Prologue::music_domain() const -> ResourceDomain { return disc_; }

auto Prologue::music_restore_generation() const -> unsigned { return music_restore_generation_; }

auto Prologue::has_battle() const -> bool { return battle_.has_value(); }

auto Prologue::play_death_effect() -> Result<bool>
{
    // 原452FB1：41C02A仅扫描condition2，返回0／18；17／19在该过滤下不可达。
    // status40在调用者先走离场，不在这里补141；声音保持在同步事件结束之后。
    if (!script_effect_audio_) { return Result<bool>::success(true); }
    auto played = script_effect_audio_(141, 0);
    if (!played) { return Result<bool>::failure(played.error()); }
    return Result<bool>::success(true);
}

auto Prologue::play_skill_effect(unsigned skill) -> void
{
    if (skill_effect_audio_ && skill && skill <= skill_effect_sounds_.size() && skill_effect_sounds_[skill - 1])
    {
        skill_effect_audio_(skill_effect_sounds_[skill - 1]);
    }
}

auto Prologue::set_skill_effect_audio(std::function<void(unsigned)> play) -> void
{
    if (skill_effect_sounds_.empty())
    {
        auto loaded = original_skill_sounds(root_);
        if (!loaded)
        {
            report_error(loaded.error());
            return;
        }
        skill_effect_sounds_ = std::move(loaded).value();
        auto followup = original_skill_sounds(root_, 1);
        if (!followup)
        {
            report_error(followup.error());
            return;
        }
        skill_followup_sounds_ = std::move(followup).value();
    }
    skill_effect_audio_ = std::move(play);
}

auto Prologue::set_ending_effect_audio(AniAudio::Play play, AniAudio::Stop stop) -> void
{
    if (ending_)
    {
        ending_->set_music_audio(music_audio_, midi_audio_);
        ending_->set_effect_audio(root_, std::move(play), std::move(stop));
    }
}

auto Prologue::ending_done() const -> bool { return ending_ && ending_->done(); }

auto Prologue::continue_s1_finale() -> bool
{
    if (!events.s1_rules || events.stage != 35 || !ending_done()) { return false; }
    story_route_ = campaign().selected_route(events);
    if (!story_route_) { return false; }
    ending_.reset();
    phase_ = Phase::story_ready;
    return true;
}

auto Prologue::skip_ending_movie() -> bool { return ending_ && ending_->skip_movie(); }

auto Prologue::ending_page() const -> size_t { return ending_ ? ending_->page() : 0; }

auto Prologue::ending_pages() const -> size_t { return ending_ ? ending_->pages() : 0; }

auto Prologue::ending_description() const -> std::string { return ending_ ? ending_->phase_description() : std::string{}; }

auto Prologue::restore_terminal_ending() -> void
{
    ending_.emplace(root_, events, disc_);
    phase_ = Phase::campaign_blocked;
    campaign_blocker_.clear();
}

auto Prologue::campaign_modal() const -> bool { return phase_ == Phase::campaign_dialogue || phase_ == Phase::campaign_rewards || phase_ == Phase::campaign_defeat || phase_ == Phase::interbattle || phase_ == Phase::campaign_blocked; }

auto Prologue::campaign_dialogue() const -> bool { return phase_ == Phase::campaign_dialogue; }

auto Prologue::campaign_defeated() const -> bool { return phase_ == Phase::campaign_defeat; }

auto Prologue::s1_preview_finished() const -> bool
{
    return phase_ == Phase::campaign_rewards && campaign_settled_ && events.s1_preview_last_stage == events.stage;
}

auto Prologue::defeat_finished() const -> bool { return campaign_defeated() && !defeat_frames_.empty() && defeat_frame_ >= defeat_frames_.size(); }

auto Prologue::campaign_reward_report() const -> bool { return phase_ == Phase::campaign_rewards; }

auto Prologue::verify_campaign_victory(bool side_route) -> bool
{
    if (!events.s1_rules || !in_battle() || !battle_ || computer_actions() || battle_->state() != Battle::State::idle
        || !original_save_boundary_ready() || campaign_decision_ || !script_queue_.empty()
        || (side_route && !campaign().stage(events.stage).side))
    {
        return false;
    }
    dispatch_campaign(true);
    if (!campaign_decision_ || campaign_decision_->outcome != Campaign::Outcome::victory) { return false; }
    if (side_route) { s1_side_discovered_ = true; }
    return true;
}

auto Prologue::s1_side_prompt() -> Confirmation* { return s1_side_prompt_ ? &*s1_side_prompt_ : nullptr; }

auto Prologue::resolve_s1_side_route() -> Result<bool>
{
    if (!s1_side_prompt_ || !s1_side_prompt_->result()) { return Result<bool>::success(false); }
    story_route_ = *s1_side_prompt_->result() ? campaign().stage(events.stage).side : campaign().selected_route(events);
    s1_side_prompt_.reset();
    phase_ = Phase::story_ready;
    return Result<bool>::success(true);
}

auto Prologue::last_reaction_target() const -> unsigned { return map_.last_reaction_target(); }

auto Prologue::last_reaction_left() const -> bool { return map_.last_reaction_left(); }

auto Prologue::reaction_draws() const -> uint64_t { return map_.reaction_draws(); }

auto Prologue::visible_exit_cells() const -> std::vector<std::pair<int, int>> { return map_.visible_exit_cells(); }

auto Prologue::last_reaction_bitmap() const -> const std::vector<uint8_t>& { return map_.last_reaction_bitmap(); }

auto Prologue::expected_reaction_bitmap(unsigned id, bool left) const -> std::vector<uint8_t> { return map_.expected_reaction_bitmap(id, left); }

auto Prologue::interbattle_active() const -> bool { return phase_ == Phase::interbattle; }

auto Prologue::interbattle_services_allowed() const -> bool { return interbattle_active() && interbattle_ && interbattle_->services_allowed(); }

auto Prologue::campaign_blocker() const -> const std::string&
{
    static const std::string aiFailure = "470EF6 AI skill transaction failed; state retained, reload required";
    if (battle_ && battle_->ai_skill_failed()) { return aiFailure; }
    return campaign_blocker_;
}

auto Prologue::set_campaign_blocker(std::string message) -> void
{
    campaign_blocker_ = std::move(message);
    phase_ = Phase::campaign_blocked;
}

auto Prologue::autosave_requests() const -> const std::vector<s2ne::Campaign::SaveRequest>& { return autosave_requests_; }

auto Prologue::campaign_travel_pending() const -> bool { return travel_map_.has_value(); }

auto Prologue::campaign_travel_active() const -> bool { return travel_map_ && !travel_map_->travel_done(); }

auto Prologue::begin_campaign_travel(Worldmap map) -> void
{
    map.begin_travel();
    travel_map_ = std::move(map);
}

auto Prologue::clear_autosave_requests() -> void { autosave_requests_.clear(); }

auto Prologue::set_campaign_reward_adapter(std::function<bool(Events&, const Campaign::Settlement&)> callback) -> void { campaign_reward_adapter_ = std::move(callback); }

auto Prologue::set_physical_loot_finish(std::function<Result<bool>(bool)> callback) -> void
{
    physical_loot_finish_ = std::move(callback);
    if (battle_) { battle_->set_physical_loot_finish(physical_loot_finish_); }
}

auto Prologue::retain_death_rollback(std::function<void()> rollback) -> void
{
    if (synchronous_death_baseline_ && rollback) { death_presentation_commits_.push_back(std::move(rollback)); }
}

auto Prologue::growth_active() const -> bool { return bool(growth_finish_); }

auto Prologue::begin_reward_growth(Progression::PendingGrowth pending, uint32_t seconds, std::function<void(bool)> finish) -> bool
{
    if (growth_active()) { return false; }
    reward_growth_external_ = true;
    growth_ = std::move(pending);
    growth_seconds_ = seconds;
    growth_finish_ = std::move(finish);
    advance_growth();
    return true;
}

auto Prologue::reward_growth() const -> const Progression::PendingGrowth& { return *growth_; }

auto Prologue::experience_notice() const -> int { return growth_active() && growth_ ? growth_->experience_notice() : 0; }

auto Prologue::draw_experience_notice(const Menu& font, std::vector<uint8_t>& image) const -> Result<bool>
{
    const auto& unit = growth_->unit();
    auto text = font.text_bytes(2);
    auto replace = [&](const char* marker, const std::vector<uint8_t>& value)
    {
        auto found = std::search(text.begin(), text.end(), marker, marker + 2);
        if (found == text.end()) { return false; }
        auto offset = found - text.begin();
        text.erase(found, found + 2);
        text.insert(text.begin() + offset, value.begin(), value.end());
        return true;
    };
    const auto amount = std::to_string(experience_notice());
    if (!replace("%s", unit.name) || !replace("%d", { amount.begin(), amount.end() })) { return Result<bool>::failure(make_error("Original experience notice format mismatch")); }
    const size_t panel = sprite_offset(2, 208 - 142);
    const int width = int(word(cel_, panel)) + 1, height = int(word(cel_, panel + 2)) + 1;
    auto [sx, sy] = map_.screen_position(unit.x, unit.y);
    int top = sy + 32 - int(map_.unit_height(unit.appearance, unit.direction, unit.animation_action)) - height;
    if (top < 0) { top = sy + 32; }
    top = std::clamp(top, 0, 470 - height);
    const int left = std::clamp(sx + 32 - width / 2, 16, 634 - width);
    auto drawn = draw_original_cel_shadow(image, cel_, pal_, 208, left, top);
    if (drawn) { drawn = try_sprite(image, panel, false, left, top); }
    if (!drawn) { return drawn; }
    return font.try_draw_original_large(image, text, left + width / 2 - (int(text.size()) - 3) * 6 - 24, top + height / 2 - 12, 42);
}

auto Prologue::draw_pickup_notice(const Menu& font, std::vector<uint8_t>& image, size_t unit_index, unsigned item_id) const -> Result<bool>
{
    const auto& unit = events.units.at(unit_index);
    const size_t panel = sprite_offset(2, 209 - 142);
    const int width = int(word(cel_, panel)) + 1, height = int(word(cel_, panel + 2)) + 1;
    auto [sx, sy] = map_.screen_position(unit.x, unit.y);
    int top = sy + 32 - int(map_.unit_height(unit.appearance, unit.direction, unit.animation_action)) - height;
    if (top < 0) { top = sy + 32; }
    top = std::min(top, 470 - height);
    const int left = std::clamp(sx + 32 - width / 2, 10, 639 - width);
    auto drawn = draw_original_cel_shadow(image, cel_, pal_, 209, left, top);
    if (drawn) { drawn = try_sprite(image, panel, false, left, top); }
    if (!drawn) { return drawn; }
    auto text = unit.name;
    text.push_back(' ');
    const auto acquired = font.text_bytes(0x98 / 4);
    text.insert(text.end(), acquired.begin(), acquired.end());
    drawn = font.try_draw_original_large(image, text, left + 38, top + 30, 42);
    if (!drawn) { return drawn; }
    const size_t name_start = 2 + size_t(item_id - 1) * 38 + 2;
    std::vector<uint8_t> name;
    for (size_t i = 0; i < 12 && caption_items_.at(name_start + i); ++i) { name.push_back(caption_items_[name_start + i]); }
    drawn = font.try_draw_original_large(image, name, left + 86, top + 62, 74);
    if (drawn) { drawn = draw_original_cel(image, cel_, pal_, item_id + 492, left + 38, top + 62, ZeroRun::transparent); }
    if (!drawn) { return drawn; }
    return font.try_draw_original_large(image, { 'x', ' ', ' ', '1' }, left + 276, top + 62, 74);
}

auto Prologue::learning_notice() const -> const std::vector<uint8_t>*
{
    if (!growth_active() || !growth_ || growth_->learning_name().empty()) { return nullptr; }
    return &growth_->learning_name();
}

auto Prologue::reject_growth() -> void
{
    if (!growth_finish_) { return; }
    auto finish = std::move(growth_finish_);
    growth_finish_ = {};
    reward_growth_external_ = false;
    finish(false);
    growth_.reset();
}

auto Prologue::growth_step() const -> const Progression::GrowthStep*
{
    if (!growth_ || !growth_->step()) { return nullptr; }
    return &*growth_->step();
}

auto Prologue::confirm_growth() -> void
{
    if (!growth_ || !growth_presented_) { return; }
    if (growth_->confirm_experience())
    {
        advance_growth();
        return;
    }
    if (growth_->confirm_learning())
    {
        advance_growth();
        return;
    }
    growth_->confirm();
    advance_growth();
}

auto Prologue::set_physical_loot_commit(std::function<Result<bool>(const std::vector<Events::Unit>&, const std::vector<Battle::PhysicalSettlement>&)> callback) -> void
{
    physical_loot_commit_ = std::move(callback);
    if (battle_) { battle_->set_physical_loot_commit(physical_loot_commit_); }
}

auto Prologue::set_campaign_arrival_adapter(std::function<std::optional<ArrivalTransaction>(const Events&, unsigned)> callback, unsigned already_inserted_turn) -> void
{
    campaign_arrival_adapter_ = std::move(callback);
    arrivals_turn_ = already_inserted_turn;
}

auto Prologue::mark_campaign_arrivals_inserted(unsigned turn) -> void { arrivals_turn_ = turn; }

auto Prologue::try_normalize_campaign_roster(Events restored, unsigned already_inserted_turn) -> Result<bool>
{
    if (restored.stage != events.stage || restored.difficulty != events.difficulty || (battle_ && (battle_->animating_movement() || battle_->combat_feedback_active())) || !script_queue_.empty())
    {
        return Result<bool>::failure(make_error("Campaign roster normalization is not idle"));
    }
    auto staged_battle = battle_;
    if (staged_battle)
    {
        staged_battle->set_hostile_resources(restored);
    }
    using std::swap;
    swap(events, restored);
    swap(battle_, staged_battle);
    arrivals_turn_ = already_inserted_turn;
    return Result<bool>::success(true);
}

auto Prologue::normalize_campaign_roster(Events restored, unsigned already_inserted_turn) -> void
{
    auto result = try_normalize_campaign_roster(std::move(restored), already_inserted_turn);
    if (!result)
    {
        report_error(result.error());
    }
}

auto Prologue::set_campaign_scripted_roles_adapter(std::function<std::optional<ArrivalTransaction>(const Events&, size_t)> callback) -> void { campaign_scripted_roles_adapter_ = std::move(callback); }

auto Prologue::set_resource_domain(Disc disc) -> void
{
    map_.set_resource_domain(disc);
    disc_ = disc;
}

auto Prologue::set_interbattle_adapter(std::function<Interbattle::Result(Interbattle::Request)> callback) -> void { interbattle_adapter_ = std::move(callback); }

auto Prologue::select_interbattle_option(unsigned index) -> bool
{
    if (campaign_travel_active()) { return false; }
    if (!interbattle_active() || !interbattle_ || !interbattle_->select_option(index)) { return false; }
    if (interbattle_adapter_) { interbattle_->dispatch(interbattle_adapter_); }
    return true;
}

auto Prologue::campaign_scan(unsigned scan) -> void
{
    if (campaign_travel_active()) { return; }
    if (interbattle_ && interbattle_active())
    {
        interbattle_->scan(scan);
        if (interbattle_adapter_)
        {
            interbattle_->dispatch(interbattle_adapter_);
        }
    }
}

auto Prologue::interbattle_request() const -> std::optional<Interbattle::Request> { return interbattle_ ? interbattle_->request() : std::nullopt; }

auto Prologue::pending_story_route() const -> unsigned { return phase_ == Phase::story_ready ? story_route_ : 0; }

auto Prologue::campaign_next_stage() const -> unsigned
{
    if (pending_story_route()) { return pending_story_route(); }
    else if (campaign_) { return campaign_->selected_route(events); }
    else
    {
        return 0;
    }
}

auto Prologue::restore_campaign_entry(Events restored) -> void
{
    for (size_t i = 0; i < restored.event_count(); ++i)
    {
        if (restored.type(i) != 6 || restored.condition(i) != 2) { continue; }
        for (auto& role : restored.units)
        {
            for (unsigned offset : { 5u, 7u, 9u })
            {
                const int id = restored.event_word(i, offset);
                if (id > 0 && int(role.id) == id) { role.status_flags &= ~0x80u; }
            }
        }
    }
    restore_battle(std::move(restored), 1);
    restored_story_pending_ = false;
    phase_ = Phase::briefing;
    briefing_offset_ = 0;
    prepare_briefing();
}

auto Prologue::try_restore_campaign_story(Events restored) -> Result<bool>
{
    if (campaign().stage(restored.stage).mode != 3)
    {
        return Result<bool>::failure(make_error("Not an original story stage"));
    }
    restore_campaign_entry(std::move(restored));
    return Result<bool>::success(true);
}

auto Prologue::restore_campaign_story(Events restored) -> void
{
    auto result = try_restore_campaign_story(std::move(restored));
    if (!result)
    {
        report_error(result.error());
    }
}

auto Prologue::try_resume_campaign_story_route(Events restored) -> Result<bool>
{
    if (!pending_story_route() || restored.stage != pending_story_route())
    {
        return Result<bool>::failure(make_error("Original story route not authorized"));
    }
    restore_campaign_entry(std::move(restored));
    if (auto request = Campaign::save_request(Campaign::SavePoint::before_stage_story, 0, 1))
    {
        autosave_requests_.push_back(*request);
    }
    return Result<bool>::success(true);
}

auto Prologue::resume_campaign_story_route(Events restored) -> void
{
    auto result = try_resume_campaign_story_route(std::move(restored));
    if (!result)
    {
        report_error(result.error());
    }
}

auto Prologue::try_resume_campaign_stage(Events restored) -> Result<bool>
{
    // Caller must merge persistent original role/global state before publication.
    // Reloading fresh stage units alone would silently discard level/equipment.
    if (!interbattle_active() || !interbattle_ || !interbattle_->closed() || restored.stage != campaign_next_stage())
    {
        return Result<bool>::failure(make_error("Campaign continuation not authorized"));
    }
    auto completedTravel = std::move(travel_map_);
    restore_battle(std::move(restored), 1);
    travel_map_ = std::move(completedTravel);
    restored_story_pending_ = false;
    phase_ = Phase::briefing;
    briefing_offset_ = 0;
    prepare_briefing();
    if (auto request = Campaign::save_request(Campaign::SavePoint::before_stage_story, 0, 1))
    {
        autosave_requests_.push_back(*request);
    }
    return Result<bool>::success(true);
}

auto Prologue::resume_campaign_stage(Events restored) -> void
{
    auto result = try_resume_campaign_stage(std::move(restored));
    if (!result)
    {
        report_error(result.error());
    }
}

Prologue::Prologue(const std::filesystem::path& root, unsigned difficulty, InitializationTag) : unit_status_(root), map_(root), root_(root), events(root, difficulty)
{
    map_.set_viewport_extension(ui_offset_x(), ui_offset_y());
    if (!events.s1_rules)
    {
        const auto json_path = stage_content_file(root, "stage-140.json");
        auto override_result = events.try_load_opening_dialogue_override(json_path);
        if (!override_result)
        {
            fatal(override_result.error());
        }
    }
}

auto Prologue::initialize(const std::filesystem::path& root) -> Result<bool>
{
    auto cel = read_shared_resource(root / "SUPERSP.CEL"), pal = read_shared_resource(root / "SUPERSP.PAL"), items = read_shared_resource(root / "ITEMSP.BIN");
    if (!cel)
    {
        return Result<bool>::failure(cel.error());
    }
    if (!pal)
    {
        return Result<bool>::failure(pal.error());
    }
    if (!items)
    {
        return Result<bool>::failure(items.error());
    }
    cel_ = std::move(cel).value();
    pal_ = std::move(pal).value();
    caption_items_ = std::move(items).value();
    if (pal_.size() < 3)
    {
        return Result<bool>::failure(make_error("Missing dialogue palette"));
    }
    pal_.at(0) = pal_.at(1) = pal_.at(2) = 0;
    palette_effects_.emplace(pal_);
    // sub_4262EC builds pointers by adding each directory length to the previous pointer.
    // Its merged slots address the following CEL payload, rather than directory slot n-1.
    for (auto [id, width, height] : std::array<std::array<unsigned, 3>, 4>{ { { 149, 203, 49 }, { 150, 202, 49 }, { 152, 325, 1 }, { 153, 326, 1 } } })
    {
        auto offset = try_sprite_offset(2, id - 142);
        if (!offset)
        {
            return Result<bool>::failure(offset.error());
        }
        size_t p = offset.value();
        if (word(cel_, p) + 1 != width || word(cel_, p + 2) + 1 != height)
        {
            return Result<bool>::failure(make_error("Merged CEL index mismatch"));
        }
    }
    if (events.s1_rules) { return try_import_dialogue_resources(root); }
    while (event_ < events.event_count() && !events.turn_trigger(event_, 1))
    {
        ++event_;
    }
    if (event_ == events.event_count())
    {
        return Result<bool>::failure(make_error("Missing original turn-one event"));
    }
    map_.set_dynamic_object_chains(events.dynamic_object_chains);
    map_.load(events.map_id);
    map_.center(events.units.front().x, events.units.front().y);
    return try_prepare();
}

auto Prologue::create(const std::filesystem::path& root, unsigned difficulty) -> Result<std::unique_ptr<Prologue>>
{
    auto result = std::make_unique<Prologue>(root, difficulty, InitializationTag{});
    auto initialized = result->initialize(root);
    if (!initialized)
    {
        return Result<std::unique_ptr<Prologue>>::failure(initialized.error());
    }
    return Result<std::unique_ptr<Prologue>>::success(std::move(result));
}

Prologue::Prologue(const std::filesystem::path& root, unsigned difficulty) : Prologue(root, difficulty, InitializationTag{})
{
    auto initialized = initialize(root);
    if (!initialized)
    {
        fatal(initialized.error());
    }
}

auto Prologue::imported_preview() const -> bool { return imported_preview_; }

auto Prologue::create_imported_preview(const std::filesystem::path& root, unsigned difficulty) -> Result<std::unique_ptr<Prologue>>
{
    auto host = create(root, difficulty);
    if (!host) { return host; }
    const auto directory = legacy_dr_preview_root(root);
    auto roster = Events::create(root, difficulty);
    if (!roster) { return Result<std::unique_ptr<Prologue>>::failure(roster.error()); }
    auto stage = roster.value().try_import_stage(directory, 401);
    if (!stage) { return Result<std::unique_ptr<Prologue>>::failure(stage.error()); }
    auto map = Map::try_import_resources(directory, root);
    if (!map) { return Result<std::unique_ptr<Prologue>>::failure(map.error()); }
    auto loaded = map.value().try_load(roster.value().map_id);
    if (!loaded) { return Result<std::unique_ptr<Prologue>>::failure(loaded.error()); }
    auto battle = Battle::try_load_imported(root, directory, roster.value());
    if (!battle) { return Result<std::unique_ptr<Prologue>>::failure(battle.error()); }
    auto& result = *host.value();
    auto portraits = result.unit_status_.try_import_png_portraits(directory / "portraits");
    if (!portraits) { return Result<std::unique_ptr<Prologue>>::failure(portraits.error()); }
    result.imported_png_portraits_ = true;
    result.events = std::move(roster).value();
    result.map_ = std::move(map).value();
    result.map_.set_viewport_extension(ui_offset_x(), ui_offset_y());
    result.map_.center(result.events.units.front().x, result.events.units.front().y);
    result.battle_.emplace(std::move(battle).value());
    result.imported_preview_ = true;
    result.phase_ = Phase::battle;
    result.finished = true;
    return host;
}

auto Prologue::try_import_dialogue_resources(const std::filesystem::path& directory) -> Result<bool>
{
    auto portraits = read_resource(directory / "portraits.bin"), palette = read_resource(directory / "portraits.pal");
    if (!portraits) { return Result<bool>::failure(portraits.error()); }
    if (!palette) { return Result<bool>::failure(palette.error()); }
    auto status = unit_status_;
    auto imported = status.try_import_portraits(directory);
    if (!imported) { return imported; }
    unit_status_ = std::move(status);
    dr_portraits_ = std::move(portraits).value();
    dr_palette_ = std::move(palette).value();
    return Result<bool>::success(true);
}

auto Prologue::choosing() const -> bool { return phase_ == Phase::choice; }

auto Prologue::in_battle() const -> bool { return phase_ == Phase::battle; }

auto Prologue::idle_pose_time() const -> uint64_t { return idle_clock_.pose_time(); }

auto Prologue::palette_cycle_due() const -> bool { return palette_effects_ && palette_effects_->cycle_due(animation_elapsed_); }

auto Prologue::hostile_actions() const -> bool { return phase_ == Phase::hostile_actions; }

auto Prologue::automatic_actions() const -> bool { return phase_ == Phase::automatic_actions; }

auto Prologue::npc_actions() const -> bool { return phase_ == Phase::npc_actions; }

auto Prologue::computer_actions() const -> bool { return hostile_actions() || automatic_actions() || npc_actions(); }

auto Prologue::combat_feedback() const -> const s2ne::Feedback* { return battle_ ? &battle_->combat_feedback() : nullptr; }

auto Prologue::battle_intro() const -> bool { return phase_ == Phase::battle_intro; }

auto Prologue::enable_presentation_timing() -> void
{
    presentation_driven_ = true;
    map_.enable_disappearance_presentation();
    if (battle_) { battle_->enable_movement_presentation(); }
}

auto Prologue::teleport_active() const -> bool { return teleport_.has_value(); }

auto Prologue::inject_spell_transfer_final_failure_for_test() -> bool
{
    if (!teleport_ || !spell_transfer_publish_) { return false; }
    spell_transfer_final_failure_for_test_ = true;
    return true;
}

auto Prologue::spell_summon_active() const -> bool { return bool(summon_publish_); }

auto Prologue::inject_spell_summon_failure_for_test() -> bool
{
    if (!summon_publish_ || !summon_map_ || !summon_map_->summon_growth_target()) { return false; }
    summon_roster_.at(*summon_map_->summon_growth_target()).animation_action = 8;
    return true;
}

auto Prologue::begin_spell_summon(std::vector<Events::Unit> roster, unsigned target, std::function<void()> publish) -> Result<bool>
{
    if (!battle_ || teleport_ || summon_publish_ || !publish || target >= roster.size())
    {
        return Result<bool>::failure(make_error("Invalid465E04 staged summon"));
    }
    auto candidate = map_;
    auto started = candidate.begin_summon_growth(roster, target, battle_->turn());
    if (!started) { return started; }
    if (script_effect_audio_)
    {
        auto played = script_effect_audio_(136, 0);
        if (!played) { return Result<bool>::failure(played.error()); }
    }
    summon_map_ = std::move(candidate);
    summon_roster_ = std::move(roster);
    summon_publish_ = std::move(publish);
    return Result<bool>::success(true);
}

auto Prologue::set_spell_transfer_visual_source(unsigned target) -> void { spell_transfer_visual_source_ = target; }

auto Prologue::inject_spell_transfer_failure_for_test() -> bool
{
    if (!teleport_ || !spell_transfer_publish_) { return false; }
    spell_transfer_roster_.at(teleport_->target).animation_action = 8;
    return true;
}

auto Prologue::rollback_teleport() -> void
{
    summon_map_.reset();
    summon_roster_.clear();
    summon_publish_ = {};
    if (!teleport_baseline_)
    {
        return;
    }
    events = std::move(*teleport_baseline_);
    *battle_ = std::move(*teleport_battle_baseline_);
    battle_->rollback_teleport();
    map_.camera_x = teleport_camera_.first;
    map_.camera_y = teleport_camera_.second;
    map_.cancel_teleport_arrival();
    if (teleport_map_baseline_) { map_ = std::move(*teleport_map_baseline_); }
    teleport_map_baseline_.reset();
    teleport_.reset();
    teleport_baseline_.reset();
    teleport_battle_baseline_.reset();
    spell_transfer_publish_ = {};
    spell_transfer_final_failure_for_test_ = false;
    spell_transfer_roster_.clear();
}

auto Prologue::begin_spell_transfer(unsigned target, Battle::Point destination, std::function<void()> publish) -> bool
{
    if (teleport_ || !battle_ || target >= events.units.size() || !publish) { return false; }
    teleport_baseline_ = events;
    teleport_battle_baseline_ = *battle_;
    teleport_map_baseline_ = map_;
    teleport_camera_ = { map_.camera_x, map_.camera_y };
    spell_transfer_roster_ = events.units;
    const auto action = spell_transfer_roster_[target].action_state;
    teleport_ = Teleport{ target, 0, destination, action, false };
    teleport_->pose_time = animation_elapsed_;
    spell_transfer_publish_ = std::move(publish);
    return true;
}

auto Prologue::scripted_destination(const Events& source, int x, int y) const -> Result<Battle::Point>
{
    auto initialization = Initialization::create(root_);
    if (!initialization) { return Result<Battle::Point>::failure(initialization.error()); }
    auto placement = initialization.value().try_placement_map(root_, source.map_id);
    if (!placement) { return Result<Battle::Point>::failure(placement.error()); }
    if (x < 0 || y < 0 || x >= int(placement.value().width) || y >= int(placement.value().height))
    {
        return Result<Battle::Point>::failure(make_error("Script destination outside map"));
    }
    std::array<std::vector<Save::UnitRecord>, 2> armies;
    for (const auto& unit : source.units)
    {
        Save::UnitRecord record{};
        record[0x33] = uint8_t(unit.status_flags);
        for (unsigned byte = 0; byte < 4; ++byte)
        {
            record[0x23 + byte] = uint8_t(uint32_t(unit.x) >> (byte * 8));
            record[0x27 + byte] = uint8_t(uint32_t(unit.y) >> (byte * 8));
        }
        armies[unit.hostile()].push_back(record);
    }
    const auto destination = Initialization::place(x, y, placement.value(), armies[0], armies[1]);
    return Result<Battle::Point>::success({ destination.first, destination.second });
}

auto Prologue::begin_scripted_role_movement(Events& source, size_t event, bool dry_run) -> Result<bool>
{
    const auto* actor = script_present_role(source, source.event_word(event, 5));
    const auto* target = script_present_role(source, source.event_word(event, 7));
    if (!actor || !target) { return Result<bool>::success(false); }
    if (!battle_) { return Result<bool>::failure(make_error("Script role movement battlefield unavailable")); }
    auto destination = scripted_destination(source, target->x, target->y);
    if (!destination) { return Result<bool>::failure(destination.error()); }
    const auto movement_class = source.movement_class(*actor);
    if (movement_class == 2)
    {
        // 原2FC15先构建路线，2FED9的类型2再以302AC的194特效直接移至终点。
        if (!battle_->scripted_route(*actor, destination.value())) { return Result<bool>::failure(make_error("Script role movement route unavailable")); }
        return begin_scripted_teleport(source, event, dry_run);
    }
    if (movement_class > 5) { return Result<bool>::failure(make_error("Script role movement class unsupported")); }
    if (dry_run)
    {
        if (!battle_->scripted_route(*actor, destination.value())) { return Result<bool>::failure(make_error("Script role movement route unavailable")); }
        return Result<bool>::success(true);
    }
    Track track;
    if (!track.begin(*battle_, *actor, destination.value(), movement_class, {}, true)) { return Result<bool>::failure(make_error("Script role movement route unavailable")); }
    story_movement_event_ = event;
    story_movement_unit_ = size_t(actor - source.units.data());
    story_movement_follow_ = false;
    track.apply(source.units.at(story_movement_unit_));
    story_movement_ = std::move(track);
    phase_ = Phase::story_movement;
    return Result<bool>::success(true);
}

auto Prologue::begin_scripted_teleport(Events& source, size_t event, bool dryRun) -> Result<bool>
{
    auto* role = original_script_role(source, source.event_word(event, 5));
    if (!role || !(role->status_flags & 0x80)) { return Result<bool>::success(false); }
    if (!battle_ || teleport_) { return Result<bool>::failure(make_error("Script teleport presentation unavailable")); }
    if (!script_effect_audio_) { return Result<bool>::failure(make_error("Script teleport sound adapter unavailable")); }
    int x = source.event_word(event, 7), y = source.event_word(event, 9);
    if (source.condition(event) == 39 || source.condition(event) == 40)
    {
        const auto* destination_role = script_present_role(source, source.event_word(event, 7));
        if ((role->status_flags & 0xA0) != 0x80 || !destination_role) { return Result<bool>::success(false); }
        x = destination_role->x;
        y = destination_role->y;
    }
    auto placed = scripted_destination(source, x, y);
    if (!placed) { return Result<bool>::failure(placed.error()); }
    const auto destination = placed.value();
    const auto target = unsigned(role - source.units.data());
    auto candidate = map_;
    if (!candidate.begin_teleport_arrival(source.units, target, battle_->turn(), true, animation_elapsed_, 194))
    {
        return Result<bool>::failure(make_error("Script teleport source bitmap unavailable"));
    }
    if (dryRun) { return Result<bool>::success(true); }
    if (!begin_spell_transfer(target, destination, [this, event, target, destination]
            {
                events.units.at(target).x = destination.x;
                events.units.at(target).y = destination.y;
                if (synchronous_death_active())
                {
                    death_presentation_presented_ = true;
                    phase_ = Phase::battle;
                    return;
                }
                event_ = event;
                line_ = 0;
                if (events.line_count(event))
                {
                    phase_ = Phase::flag_dialogue;
                    prepare();
                    return;
                }
                events.complete(event);
                dispatch_story();
            }))
    {
        return Result<bool>::failure(make_error("Script teleport transaction rejected"));
    }
    teleport_->scripted = true;
    death_presentation_presented_ = false;
    return Result<bool>::success(true);
}

auto Prologue::configure_teleport() -> void
{
    if (!battle_ || !presentation_driven_)
    {
        return;
    }
    battle_->set_teleport_presenter([this](unsigned index, Battle::Point destination)
        {
            if (teleport_ || index >= events.units.size())
            {
                return false;
            }
            teleport_baseline_ = events;
            teleport_battle_baseline_ = *battle_;
            teleport_map_baseline_ = map_;
            teleport_camera_ = { map_.camera_x, map_.camera_y };
            auto& u = events.units[index];
            teleport_ = Teleport{ index, 0, destination, u.action_state, false };
            teleport_->pose_time = animation_elapsed_;
            return true;
        });
}

auto Prologue::begin_scripted_hp(Events& source, size_t event, bool dry_run) -> Result<bool>
{
    auto* role = original_script_role(source, source.event_word(event, 5));
    if (!role) { return Result<bool>::success(false); }
    if (script_hp_death_required(source, event, *role))
    {
        if (!battle_) { return Result<bool>::failure(make_error("Script HP death requires battlefield")); }
        if ((role->status_flags & 0x10) && !source.army_status) { return Result<bool>::failure(make_error("Script HP summon death army baseline unavailable")); }
        auto storage = std::make_unique<Events>(source);
        auto& staged = *storage;
        staged.complete(event);
        staged.flags = source.flags;
        const size_t target = size_t(role - source.units.data());
        staged.units[target].hp = script_event_hp(source, event, *role);
        const bool disappearance = source.condition(event) == 38;
        if (!disappearance) { staged.units[target].ending_losses = uint16_t(staged.units[target].ending_losses + 1); }
        if (!disappearance)
        {
            auto ready = DeathDispatch::continuation(staged, role->id, [this](const Events& e, size_t i) -> Result<bool>
                {
                    if (e.condition(i) == 1 && (!script_effect_audio_ || !stop_effect_audio_)) { return Result<bool>::failure(make_error("Script HP death effect adapter unavailable")); }
                    if (e.condition(i) == 2 && !music_audio_) { return Result<bool>::failure(make_error("Script HP death music adapter unavailable")); }
                    return Result<bool>::success(true);
                },
                [this](Events& candidate, size_t index)
                {
                    auto ready = begin_death_presentation(candidate, index, true);
                    if (ready && ready.value() && candidate.type(index) == 12 && (candidate.condition(index) == 34 || candidate.condition(index) == 35 || candidate.condition(index) == 37))
                    {
                        auto* unit = original_script_role(candidate, candidate.event_word(index, 5));
                        if (unit && (unit->status_flags & 0xA0) == 0x80) { unit->hp = script_event_hp(candidate, index, *unit); }
                    }
                    return ready;
                },
                true);
            if (!ready.supported) { return Result<bool>::failure(make_error("Script HP death continuation unavailable")); }
        }
        else
        {
            auto candidate = map_;
            if (!candidate.begin_disappearance(staged.units, unsigned(target), battle_->turn(), animation_elapsed_))
            {
                return Result<bool>::failure(make_error("Script role disappearance unavailable"));
            }
        }
        if (dry_run)
        {
            return Result<bool>::success(true);
        }
        if (script_hp_death_) { return Result<bool>::failure(make_error("Script HP death already pending")); }
        if (!script_hp_baseline_ && !synchronous_death_active())
        {
            script_hp_baseline_ = std::make_unique<Events>(source);
            script_hp_battle_baseline_ = std::make_unique<Battle>(*battle_);
            script_hp_map_baseline_ = std::make_unique<Map>(map_);
        }
        script_hp_death_ = ScriptHpDeath{ event, target };
        source = std::move(staged);
        death_presentation_presented_ = false;
        return Result<bool>::success(true);
    }
    auto storage = std::make_unique<Events>(source);
    auto& staged = *storage;
    auto applied = original_death_state_handler(staged, event);
    if (!applied || !applied.value() || dry_run) { return applied; }
    source = std::move(staged);
    if (synchronous_death_active())
    {
        death_presentation_presented_ = true;
        return Result<bool>::success(true);
    }
    event_ = event;
    line_ = 0;
    if (source.line_count(event))
    {
        phase_ = Phase::flag_dialogue;
        if (!prepare()) { return Result<bool>::failure(make_error("Script HP dialogue unavailable")); }
    }
    else
    {
        source.complete(event);
        dispatch_story();
    }
    return Result<bool>::success(true);
}

auto Prologue::evacuation_active() const -> bool { return evacuation_.active(); }

auto Prologue::start_scripted_hp_death() -> Result<bool>
{
    const auto pending = *script_hp_death_;
    script_hp_death_.reset();
    if (synchronous_death_active())
    {
        suspended_deaths_.push_back({ std::move(*synchronous_death_stack_), std::move(synchronous_death_return_), synchronous_death_phase_ });
        synchronous_death_stack_.reset();
        synchronous_death_return_ = {};
        starting_nested_death_ = true;
    }
    const bool forced_departure = events.condition(pending.event) != 38
        && DeathDispatch::inspect(events, events.units.at(pending.target).id).native_return == 0x11;
    auto complete = [this, pending, forced_departure]()
    {
        auto& unit = events.units.at(pending.target);
        const bool disappearance = events.condition(pending.event) == 38;
        if (disappearance || forced_departure || (unit.status_flags & 0x40)) { unit.status_flags &= ~0x80u; }
        else
        {
            unit.status_flags |= 0x20u;
        }
        if (!events.line_count(pending.event)) { events.complete(pending.event); }
        if (unit.action_status_runtime) { unit.action_status_runtime->at(0x33) = uint8_t(unit.status_flags); }
        if (!disappearance) { events.release_summon_slot(unit); }
        events.rebuild_army_modes(0);
        battle_->set_hostile_resources(events);
        script_hp_death_.reset();
        if (!suspended_deaths_.empty())
        {
            auto parent = std::move(suspended_deaths_.back());
            suspended_deaths_.pop_back();
            synchronous_death_stack_ = std::move(parent.stack);
            synchronous_death_return_ = std::move(parent.resume);
            synchronous_death_phase_ = parent.phase;
            death_presentation_presented_ = true;
            phase_ = Phase::battle;
            battle_->lock_skill94_death(true);
            return;
        }
        event_ = pending.event;
        line_ = 0;
        if (events.line_count(event_))
        {
            phase_ = Phase::flag_dialogue;
            if (!prepare()) { set_campaign_blocker("Script HP death dialogue unavailable"); }
        }
        else
        {
            commit_scripted_hp_death();
            dispatch_story();
        }
    };
    if (events.condition(pending.event) == 38)
    {
        if (!map_.begin_disappearance(events.units, unsigned(pending.target), battle_->turn(), animation_elapsed_))
        {
            rollback_synchronous_death();
            return Result<bool>::failure(make_error("Script role disappearance rejected"));
        }
        skill94_death_commit_ = std::move(complete);
        skill94_death_presented_ = false;
        skill94_death_frame_ = 0;
        skill94_departure_ = false;
        starting_nested_death_ = false;
        battle_->lock_skill94_death(true);
        return Result<bool>::success(true);
    }
    const bool started = begin_synchronous_death(events.units.at(pending.target).id, [this, target = pending.target, forced_departure, complete = std::move(complete)]() mutable
        {
            if (!begin_skill94_death(unsigned(target), std::move(complete), forced_departure))
            {
                rollback_synchronous_death();
                set_campaign_blocker("Script HP death presentation unavailable");
            }
        },
        nullptr, true);
    starting_nested_death_ = false;
    if (!started)
    {
        rollback_synchronous_death();
        return Result<bool>::failure(make_error("Script HP death transaction rejected"));
    }
    return Result<bool>::success(true);
}

auto Prologue::commit_scripted_hp_death() -> void
{
    script_hp_baseline_.reset();
    script_hp_battle_baseline_.reset();
    script_hp_map_baseline_.reset();
    if (forced_action_parent_ || !suspended_actions_.empty()) { return; }
    synchronous_death_baseline_.reset();
    death_map_baseline_.reset();
    death_battle_baseline_.reset();
    death_camera_baseline_.reset();
    death_presentation_commits_.clear();
}

auto Prologue::begin_death_presentation(Events& source, size_t event, bool dryRun) -> Result<bool>
{
    if (source.type(event) == 12 && source.condition(event) == 42)
    {
        auto* role = original_script_role(source, source.event_word(event, 5));
        if (!role || (role->status_flags & 0xA0) != 0x80) { return Result<bool>::success(false); }
        if (!battle_) { return Result<bool>::failure(make_error("Script forced action battlefield unavailable")); }
        auto available = std::make_unique<Battle>(*battle_);
        if (synchronous_death_active()) { available->lock_skill94_death(false); }
        const bool nested = available->can_suspend_for_scripted_action();
        if (!nested && (available->hostile_actions_active() || available->combat_feedback_active() || available->animating_movement() || scripted_action_event_))
        {
            return Result<bool>::failure(make_error("Script forced action controller unavailable"));
        }
        if (role->appearance == 141 || role->appearance == 107)
        {
            if (!script_effect_audio_) { return Result<bool>::failure(make_error("Script forced action sound adapter unavailable")); }
        }
        if (dryRun) { return Result<bool>::success(true); }
        if (nested)
        {
            if (pending_forced_action_) { return Result<bool>::failure(make_error("Script forced action already queued")); }
            pending_forced_action_ = std::pair{ event, size_t(role - source.units.data()) };
            death_presentation_presented_ = false;
            return Result<bool>::success(true);
        }
        if (synchronous_death_active())
        {
            if (!death_battle_baseline_) { death_battle_baseline_ = *battle_; }
            battle_->lock_skill94_death(false);
        }
        if (role->appearance == 141 || role->appearance == 107)
        {
            auto played = script_effect_audio_(role->appearance == 141 ? 117u : 129u, 0);
            if (!played) { return Result<bool>::failure(played.error()); }
        }
        battle_->set_hostile_resources(source);
        if (!battle_->begin_scripted_action(source.units, size_t(role - source.units.data())))
        {
            return Result<bool>::failure(make_error("Script forced action rejected"));
        }
        // 防止行动中的死亡对白重复扫描并重入同一强制行动；完成旗仍须等待控制器。
        const auto flags = source.flags;
        source.complete(event);
        source.flags = flags;
        scripted_action_event_ = event;
        death_presentation_presented_ = false;
        phase_ = Phase::automatic_actions;
        return Result<bool>::success(true);
    }
    if (source.type(event) == 12 && source.condition(event) == 41)
    {
        auto* role = original_script_role(source, source.event_word(event, 5));
        if (!role || (role->status_flags & 0xA0) != 0x80) { return Result<bool>::success(false); }
        if (!battle_) { return Result<bool>::failure(make_error("Script refresh battlefield unavailable")); }
        const int limit = source.event_word(event, 7);
        if (limit < -128 || limit > 127) { return Result<bool>::failure(make_error("Script refresh carry limit outside signed byte range")); }
        if (dryRun) { return Result<bool>::success(true); }
        if (synchronous_death_active() && !death_battle_baseline_) { death_battle_baseline_ = *battle_; }
        const uint8_t status = role->action_status_runtime ? (*role->action_status_runtime)[0x3E] : role->status3e;
        battle_->mutate_random([&](RandomStream& random, uint32_t now)
            {
                const unsigned percentage = (status & 1) ? 0 : random.bounded(11, [now]
                                                                   {
                                                                       return now;
                                                                   })
                        + 10;
                script_refresh_role(*role, percentage, limit, source.equipment_special(*role, 63));
                return true;
            });
        death_presentation_presented_ = true;
        return Result<bool>::success(true);
    }
    if (source.type(event) == 12 && source.condition(event) == 40) { return begin_scripted_role_movement(source, event, dryRun); }
    if (source.type(event) == 12 && (source.condition(event) == 34 || source.condition(event) == 35 || source.condition(event) == 37 || source.condition(event) == 38)) { return begin_scripted_hp(source, event, dryRun); }
    if (source.type(event) == 12 && (source.condition(event) == 30 || source.condition(event) == 39)) { return begin_scripted_teleport(source, event, dryRun); }
    const unsigned type = source.type(event), condition = source.condition(event);
    if (!dryRun) { death_presentation_presented_ = true; }
    if (!DeathDispatch::Stack::presentation_supported(type, condition))
    {
        return Result<bool>::failure(make_error("Unsupported synchronous presentation"));
    }
    if (type == 17 && condition == 0)
    {
        if (!battle_) { return Result<bool>::failure(make_error("Contact predicate battle unavailable")); }
        return Result<bool>::success(Campaign::contact_predicate(source, *battle_, event).value());
    }
    if (type == 21)
    {
        if (!campaign_scripted_roles_adapter_) { return Result<bool>::failure(make_error("Shared inventory script adapter unavailable")); }
        auto transaction = campaign_scripted_roles_adapter_(source, event);
        if (!transaction || transaction->events.stage != source.stage)
        {
            return Result<bool>::failure(make_error("Shared inventory script transaction rejected"));
        }
        if (!transaction->eligible) { return Result<bool>::success(false); }
        if (dryRun) { return Result<bool>::success(true); }
        if (synchronous_death_active() && transaction->commit && !transaction->rollback)
        {
            return Result<bool>::failure(make_error("Shared inventory script rollback unavailable"));
        }
        source = std::move(transaction->events);
        if (transaction->commit)
        {
            transaction->commit();
            if (synchronous_death_active()) { death_presentation_commits_.push_back(std::move(transaction->rollback)); }
        }
        return Result<bool>::success(true);
    }
    if ((type == 10 && condition == 0) || (type == 12 && (condition <= 1 || condition == 22 || condition == 27 || condition == 28 || condition == 33)))
    {
        if (!campaign_scripted_roles_adapter_) { return Result<bool>::failure(make_error("Original461110 synchronous control adapter unavailable")); }
        if (dryRun) { return Result<bool>::success(true); }
        auto transaction = campaign_scripted_roles_adapter_(source, event);
        if (!transaction || transaction->events.stage != source.stage)
        {
            return Result<bool>::failure(make_error("Original461110 synchronous control transaction rejected"));
        }
        if (transaction->commit && !transaction->rollback)
        {
            return Result<bool>::failure(make_error("Original461110 synchronous control rollback adapter unavailable"));
        }
        if (!death_battle_baseline_) { death_battle_baseline_ = *battle_; }
        source = std::move(transaction->events);
        battle_->set_hostile_resources(source);
        if (transaction->commit)
        {
            transaction->commit();
            death_presentation_commits_.push_back(std::move(transaction->rollback));
        }
        return Result<bool>::success(true);
    }
    if (type == 11 && condition == 9)
    {
        if (dryRun) { return Result<bool>::success(true); }
        phase_ = Phase::battle;
        death_presentation_presented_ = false;
        if (!begin_scripted_party_experience(event))
        {
            return Result<bool>::failure(make_error("Synchronous party growth rejected"));
        }
        return Result<bool>::success(true);
    }
    if (type == 19 && condition == 0)
    {
        return Result<bool>::success(battle_ && battle_->visited_script_marker(unsigned(source.event_word(event, 3))));
    }
    if (type == 11 && condition == 7)
    {
        auto role = std::find_if(source.units.begin(), source.units.end(), [&](const auto& unit)
            {
                return !unit.hostile() && int(unit.id) == source.event_word(event, 5);
            });
        if (role == source.units.end()) { return Result<bool>::success(false); }
        if (dryRun) { return Result<bool>::success(true); }
        const size_t index = size_t(role - source.units.begin());
        auto candidate = *role;
        // 421416 -> 462D2E直接ADD WORD，不走战斗经验倍率及999钳位。
        candidate.experience = uint16_t(candidate.experience + source.event_word(event, 7));
        std::optional<Progression::PendingGrowth> pending;
        uint32_t seconds = 0;
        battle_->mutate_random([&](RandomStream& random, uint32_t now)
            {
                pending.emplace(candidate, random);
                seconds = now;
                return true;
            });
        phase_ = Phase::battle;
        death_presentation_presented_ = false;
        if (!begin_reward_growth(std::move(*pending), seconds, [this, index](bool committed)
                {
                    if (!committed)
                    {
                        rollback_synchronous_death();
                        report_error(make_error("Original462D2E synchronous growth rejected"));
                        return;
                    }
                    events.units.at(index) = reward_growth().unit();
                    battle_->mutate_random([&](RandomStream& random, uint32_t)
                        {
                            random.restore(reward_growth().random().state());
                            return true;
                        });
                    death_presentation_presented_ = true;
                }))
        {
            return Result<bool>::failure(make_error("Original462D2E growth already pending"));
        }
        return Result<bool>::success(true);
    }
    if (type == 8 && condition == 11)
    {
        const auto role = std::find_if(source.units.begin(), source.units.end(), [&](const auto& unit)
            {
                return int(unit.id) == source.event_word(event, 7) && (unit.status_flags & 0xA0) == 0x80;
            });
        if (role == source.units.end()) { return Result<bool>::success(false); }
        auto loaded = Skill88Visual::create_scripted(root_, unsigned(source.event_word(event, 5)));
        if (!loaded) { return Result<bool>::failure(loaded.error()); }
        if (dryRun) { return Result<bool>::success(true); }
        if (skill_visual_active()) { return Result<bool>::failure(make_error("Scripted visual already active")); }
        auto visual = std::move(loaded).value();
        auto archive = read_resource(root_ / "SCRIPT_EFFECTS.BIN");
        if (!archive) { return Result<bool>::failure(archive.error()); }
        ResourceReader reader(archive.value());
        const auto offset = reader.number(2 + (unsigned(source.event_word(event, 5)) - 1) * 8, 4);
        const unsigned sound = reader.number(offset + 2, 1);
        if (!reader) { return Result<bool>::failure(reader.error()); }
        if (sound && script_effect_audio_)
        {
            auto played = script_effect_audio_(sound, 1);
            if (!played) { return Result<bool>::failure(played.error()); }
        }
        map_.center(role->x, role->y);
        auto background = prepare_visual_background([&](Map& map)
            {
                return map.skill88_background(source.units, battle_->turn(), unsigned(role - source.units.begin()), visual.tint_amount(), visual.tint_source(), std::nullopt);
            });
        if (!background) { return Result<bool>::failure(background.error()); }
        skill32_background_ = std::move(background).value();
        skill32_target_ = unsigned(role - source.units.begin());
        skill_area_center_.reset();
        skill78_targets_.clear();
        spell_cells_.clear();
        spell_followup_.reset();
        spell_dispatch_ = 0;
        skill_audio_cues_.cancel();
        skill88_visual_ = std::move(visual);
        script_visual_event_ = event;
        death_presentation_presented_ = false;
        phase_ = Phase::battle;
        return Result<bool>::success(true);
    }
    if (type == 8 && (condition == 0 || condition == 3 || condition == 4 || condition == 9 || condition == 10))
    {
        // 42064A/4207A0：定位并展示；4另保存画面并等待46C34D(100)。
        int x = source.event_word(event, 5), y = source.event_word(event, 7);
        if (condition == 3 || condition == 10 || (condition == 4 && x && !y))
        {
            const auto role = std::find_if(source.units.begin(), source.units.end(), [x](const auto& unit)
                {
                    return int(unit.id) == x && !(unit.status_flags & 0x20) && (unit.status_flags & 0x80);
                });
            if (role == source.units.end()) { return Result<bool>::success(false); }
            x = role->x;
            y = role->y;
        }
        if ((condition == 9 || condition == 10) && (x < 0 || x >= int(map_.width) || y < 0 || y >= int(map_.height * 2)))
        {
            return Result<bool>::failure(make_error("Script camera target outside map"));
        }
        if (!dryRun)
        {
            if (condition == 9 || condition == 10)
            {
                script_camera_target_ = Battle::Point{ x, y };
                script_camera_presented_ = false;
                death_presentation_presented_ = false;
                phase_ = Phase::battle;
                return Result<bool>::success(true);
            }
            map_.center(x, y);
            phase_ = Phase::battle;
            if (condition == 4)
            {
                death_camera_wait_ms_ = 1000;
                death_presentation_presented_ = false;
            }
        }
        return Result<bool>::success(true);
    }
    if (type == 8 && condition == 2)
    {
        auto* role = original_script_role(source, source.event_word(event, 5));
        if (!role) { return Result<bool>::success(false); }
        if (!dryRun) { map_.movement_camera(role->x, role->y); }
        return Result<bool>::success(true);
    }
    if (type == 6)
    {
        if (condition == 3)
        {
            if (dryRun) { return Result<bool>::success(true); }
            for (auto& role : source.units)
            {
                bool selected = false;
                for (unsigned offset : { 5u, 7u, 9u })
                {
                    const int id = source.event_word(event, offset);
                    selected |= id > 0 && int(role.id) == id;
                }
                if (!selected) { continue; }
                role.status_flags &= ~0x80u;
                if (role.action_status_runtime) { role.action_status_runtime->at(0x33) = uint8_t(role.status_flags); }
            }
            if (!death_battle_baseline_) { death_battle_baseline_ = *battle_; }
            source.rebuild_army_modes(0);
            battle_->set_hostile_resources(source);
            return Result<bool>::success(true);
        }
        if (condition == 0 || condition == 2)
        {
            if (!campaign_scripted_roles_adapter_)
            {
                return Result<bool>::failure(make_error("Original42012F synchronous source-role adapter unavailable"));
            }
            // 原raw军表只能在运行事务中连续扩充；预检不提交／模拟其副作用。
            if (dryRun) { return Result<bool>::success(true); }
            auto transaction = campaign_scripted_roles_adapter_(source, event);
            if (!transaction || transaction->events.stage != source.stage)
            {
                return Result<bool>::failure(make_error("Original42012F synchronous source-role transaction rejected"));
            }
            source = std::move(transaction->events);
            if (!dryRun)
            {
                if (!death_battle_baseline_) { death_battle_baseline_ = *battle_; }
                battle_->set_hostile_resources(source);
                if (transaction->commit)
                {
                    if (!transaction->rollback) { return Result<bool>::failure(make_error("Original42012F raw-state rollback adapter unavailable")); }
                    transaction->commit();
                    death_presentation_commits_.push_back(std::move(transaction->rollback));
                }
            }
            return Result<bool>::success(true);
        }
        if (!dryRun)
        {
            story_disappearance_event_ = event;
            story_disappearance_slot_ = 0;
            death_presentation_event_ = event;
            // 等Stack设置pending后，下一tick才开始逐角色消失。
            phase_ = Phase::battle;
        }
        return Result<bool>::success(true);
    }
    auto* role = original_script_role(source, source.event_word(event, 5));
    if (!role) { return Result<bool>::success(false); }
    if (type == 7)
    {
        if (source.movement_class(*role) > 1)
        {
            return Result<bool>::failure(make_error("Original45E107 special scripted movement presentation unavailable"));
        }
        if (dryRun) { return Result<bool>::success(true); }
        s2ne::Track track;
        if (track.begin(*battle_, *role, { source.event_word(event, 7), source.event_word(event, 9) }, source.movement_class(*role)))
        {
            story_movement_event_ = event;
            story_movement_unit_ = size_t(role - source.units.data());
            story_movement_follow_ = false;
            track.apply(*role);
            story_movement_ = std::move(track);
            phase_ = Phase::story_movement;
        }
        return Result<bool>::success(true);
    }
    if (!Campaign::living(*role)) { return Result<bool>::success(true); }
    unsigned facing = unsigned(source.event_word(event, 7)) & 3;
    if (condition == 16)
    {
        if (!dryRun)
        {
            role->direction = facing;
            role->movement_frame = 0;
            death_presentation_presented_ = false;
        }
        return Result<bool>::success(true);
    }
    if (role->status_flags & 0x10)
    {
        return Result<bool>::failure(make_error("Original440677 alternate single animation unavailable"));
    }
    if (!campaign_) { campaign_.emplace(root_); }
    // 46127C的[record+5] SAR16为WORD7动作，[record+7] SAR16为WORD9方向。
    unsigned action = unsigned(uint16_t(source.event_word(event, 7)));
    facing = unsigned(source.event_word(event, 9)) & 3;
    if (condition == 32)
    {
        auto animation = source.try_script_attack_animation(*role);
        if (!animation) { return Result<bool>::failure(animation.error()); }
        if (!animation.value()) { return Result<bool>::success(true); }
        action = *animation.value();
        facing = unsigned(source.event_word(event, 7)) & 3;
    }
    auto frames = campaign_->try_animation_sequence_length(role->appearance, action * 4 + facing);
    if (!frames) { return Result<bool>::failure(frames.error()); }
    if (!dryRun)
    {
        story_poses_ = { { size_t(role - source.units.data()), frames.value(), action, role->action_state } };
        story_turning_ = role->direction != facing;
        story_pose_elapsed_ = 0;
        story_animation_event_ = event;
        map_.center(role->x, role->y);
        role->direction = facing;
        role->animation_action = story_turning_ ? 0 : action;
        role->movement_pose = true;
        role->movement_frame = 0;
        phase_ = Phase::story_animation;
    }
    return Result<bool>::success(true);
}

auto Prologue::continue_synchronous_death() -> void
{
    if (auto next = synchronous_death_stack_->next(events))
    {
        if (*next >= events.event_count())
        {
            rollback_synchronous_death();
            report_error(make_error("Original death continuation event index out of range"));
            return;
        }
        event_ = *next;
        line_ = 0;
        phase_ = Phase::campaign_dialogue;
        if (!prepare())
        {
            rollback_synchronous_death();
        }
        return;
    }
    if (!synchronous_death_stack_->supported())
    {
        rollback_synchronous_death();
        report_error(make_error("Original death continuation reached unsupported handler; transaction rolled back"));
        return;
    }
    if (auto choice = synchronous_death_stack_->choice_pending())
    {
        event_ = *choice;
        line_ = 0;
        selection_ = 0;
        phase_ = Phase::choice;
        if (!prepare()) { rollback_synchronous_death(); }
        return;
    }
    if (synchronous_death_stack_->presentation_pending())
    {
        if (script_visual_event_) { return; }
        if (phase_ == Phase::story_movement || phase_ == Phase::story_animation || phase_ == Phase::story_disappearance) { return; }
        if (death_presentation_event_)
        {
            death_presentation_event_.reset();
            next_story_disappearance();
            return;
        }
        if (!death_presentation_presented_) { return; }
        synchronous_death_stack_->finish_presentation();
        continue_synchronous_death();
        return;
    }
    if (synchronous_death_stack_->location_notice())
    {
        auto location = map_.try_completion_location(synchronous_death_stack_->location_notice());
        if (!location)
        {
            rollback_synchronous_death();
            report_error(location.error());
            return;
        }
        death_location_ = location.value();
        while (!map_.evacuation_camera_step(location.value().first, location.value().second)) {}
        Menu font(root_);
        auto image = map_.draw();
        auto drawn = map_.draw_completion_location(font, image, location.value().first, location.value().second);
        if (!drawn)
        {
            rollback_synchronous_death();
            report_error(drawn.error());
            return;
        }
        death_location_ms_ = 4000;
        death_location_presented_ = false;
        phase_ = Phase::battle;
        return;
    }
    if (synchronous_death_stack_->evacuation_pending())
    {
        evacuation_.begin(events);
        evacuation_presented_ = false;
        evacuation_camera_done_ = false;
        evacuation_visible_steps_ = 0;
        auto selection = evacuation_.try_select(events);
        if (!selection)
        {
            rollback_synchronous_death();
            report_error(selection.error());
            campaign_blocker_ = selection.error().message;
            return;
        }
        if (auto target = selection.value())
        {
            const auto& u = events.units.at(*target);
            evacuation_camera_done_ = map_.evacuation_visible(u.x, u.y);
            phase_ = Phase::battle;
            return;
        }
        evacuation_.finish(events);
        synchronous_death_stack_->finish_evacuation(events);
        continue_synchronous_death();
        return;
    }
    synchronous_death_stack_.reset();
    if (suspended_deaths_.empty() && !script_hp_baseline_ && !forced_action_parent_ && suspended_actions_.empty() && !damage_area_baseline_)
    {
        synchronous_death_baseline_.reset();
        death_camera_baseline_.reset();
        death_presentation_commits_.clear();
        death_battle_baseline_.reset();
        death_map_baseline_.reset();
    }
    phase_ = synchronous_death_phase_;
    battle_->lock_skill94_death(false);
    auto resume = std::move(synchronous_death_return_);
    synchronous_death_return_ = {};
    resume();
}

auto Prologue::synchronous_death_active() const -> bool { return bool(synchronous_death_return_); }

auto Prologue::inject_synchronous_death_failure_for_test() -> bool
{
    if (!synchronous_death_active() && ((forced_action_parent_ && synchronous_death_baseline_) || damage_area_baseline_))
    {
        rollback_synchronous_death();
        set_campaign_blocker("Injected suspended death failure");
        return true;
    }
    if (!synchronous_death_active()) { return false; }
    event_ = unsigned(events.event_count());
    line_ = 0;
    return !prepare();
}

auto Prologue::invisibility_presentation_pending() const -> bool { return map_.invisibility_present_pending(); }

auto Prologue::original_save_boundary_ready() const -> bool { return !damage_area_baseline_ && !pending_forced_action_ && suspended_actions_.empty() && !forced_action_parent_ && !scripted_action_event_ && !story_movement_ && !story_group_ && !script_hp_death_ && !script_hp_baseline_ && suspended_deaths_.empty() && !settled_next_stage_ && !campaign_travel_active() && !script_camera_target_ && !temporary_text_ && !temporary_movie_ && !deployment_requested_ && !growth_active() && !summon_publish_ && !spirit_sight_pending && !map_.invisibility_present_pending() && !teleport_ && !skill_visual_active() && !synchronous_death_active() && !skill94_death_commit_ && (!battle_ || (!battle_->has_script_markers() && !battle_->ai_skill_pending() && !battle_->combat_feedback_active() && !battle_->animating_movement())); }

auto Prologue::temporary_text_active() const -> bool { return temporary_text_.has_value() || temporary_movie_.has_value(); }

auto Prologue::observe_music(unsigned id) -> void
{
    if (!temporary_text_) { current_script_music_ = id; }
}

auto Prologue::cancel_temporary_text() -> void
{
    if (temporary_text_) { temporary_text_->cancel(); }
    if (temporary_movie_)
    {
        const auto event = temporary_movie_event_;
        temporary_movie_.reset();
        if (settled_next_stage_)
        {
            auto continued = continue_victory_media();
            if (!continued) { set_campaign_blocker(continued.error().message); }
            return;
        }
        if (events.line_count(event))
        {
            const auto resume = phase_;
            event_ = event;
            line_ = 0;
            phase_ = Phase::flag_dialogue;
            if (battle_ && !story_stage())
            {
                script_return_ = resume;
                phase_ = Phase::campaign_dialogue;
            }
            prepare();
            return;
        }
        events.complete(event);
        if (battle_ && !story_stage()) { dispatch_campaign(); }
        else
        {
            dispatch_story();
        }
    }
}

auto Prologue::deployment_requested() const -> bool { return deployment_requested_; }

auto Prologue::commit_deployment(Events events) -> void
{
    this->events = std::move(events);
    deployment_requested_ = false;
    deployment_completed_ = true;
    if (phase_ == Phase::briefing) { return; }
    enter_stage_battle();
}

auto Prologue::synchronous_death_supported(unsigned role, bool departure_ready) -> bool
{
    auto storage = std::make_unique<Events>(events);
    auto& staged = *storage;
    return DeathDispatch::continuation(staged, role, [this](const Events& e, size_t i) -> Result<bool>
        {
            if (e.condition(i) == 1 && (!script_effect_audio_ || !stop_effect_audio_)) { return Result<bool>::failure(make_error("Original death script effect adapter unavailable")); }
            if (e.condition(i) == 2 && !music_audio_) { return Result<bool>::failure(make_error("Original death script music adapter unavailable")); }
            return Result<bool>::success(true);
        },
        [this](Events& e, size_t i)
        {
            return begin_death_presentation(e, i, true);
        },
        departure_ready)
        .supported;
}

auto Prologue::begin_synchronous_death(unsigned role, std::function<void()> resume, const Events::Unit* dying, bool departure_ready) -> bool
{
    if (synchronous_death_active() || !resume)
    {
        return false;
    }
    auto storage = std::make_unique<Events>(events);
    auto& staged = *storage;
    if (dying)
    {
        auto unit = std::find_if(staged.units.begin(), staged.units.end(), [role, dying](const auto& u)
            {
                return u.id == role && u.appearance == dying->appearance && u.hostile() == dying->hostile();
            });
        if (unit == staged.units.end() || dying->id != role) { return false; }
        *unit = *dying;
    }
    DeathDispatch::prepare_conditions(staged, role);
    auto plan = DeathDispatch::continuation(staged, role, [this](const Events& e, size_t i) -> Result<bool>
        {
            if (e.condition(i) == 1 && (!script_effect_audio_ || !stop_effect_audio_)) { return Result<bool>::failure(make_error("Original death script effect adapter unavailable")); }
            if (e.condition(i) == 2 && !music_audio_) { return Result<bool>::failure(make_error("Original death script music adapter unavailable")); }
            return Result<bool>::success(true);
        },
        [this](Events& e, size_t i)
        {
            return begin_death_presentation(e, i, true);
        },
        departure_ready);
    if (!plan.supported)
    {
        return false;
    }
    if (plan.dialogue.empty())
    {
        events.flags = staged.flags;
        resume();
        return true;
    }
    synchronous_death_phase_ = phase_;
    if (!starting_nested_death_ && !forced_action_parent_ && suspended_actions_.empty())
    {
        death_camera_baseline_ = std::pair{ map_.camera_x, map_.camera_y };
        death_map_baseline_ = map_;
        synchronous_death_baseline_ = events;
    }
    events = std::move(staged);
    synchronous_death_return_ = std::move(resume);
    synchronous_death_stack_.emplace(events, plan.dialogue.front(), [this](const Events& e, size_t i) -> Result<bool>
        {
            if (e.condition(i) == 1) { return original_script_sound(e.event_word(i, 5), script_effect_audio_, stop_effect_audio_); }
            return music_audio_(unsigned(e.event_word(i, 5)));
        },
        [this](Events& e, size_t i)
        {
            return begin_death_presentation(e, i, false);
        });
    event_ = *synchronous_death_stack_->next(events);
    line_ = 0;
    battle_->lock_skill94_death(true);
    phase_ = Phase::campaign_dialogue;
    return prepare();
}

auto Prologue::begin_skill94_death(unsigned target, std::function<void()> commit, bool forced_departure) -> bool
{
    if (skill94_death_commit_ || !commit || target >= events.units.size()) { return false; }
    auto pose = damage_area_poses();
    pose[target].status_flags &= ~0x20u;
    pose[target].hp = std::max(1, pose[target].hp);
    if (scripted_action_event_ && (events.units[target].status_flags & 0x80))
    {
        pose[target].first_turn = std::min(pose[target].first_turn, int(battle_->turn()));
        pose[target].last_turn = 0;
    }
    auto candidate = map_;
    const bool departure = forced_departure || (events.units[target].status_flags & 0x40);
    if (departure)
    {
        pose[target].status_flags |= 0x80u;
        if (!candidate.begin_teleport_arrival(pose, target, battle_->turn(), true, animation_elapsed_)) { return false; }
    }
    else
    {
        if (!candidate.begin_disappearance(pose, target, battle_->turn(), animation_elapsed_, true)) { return false; }
        auto sounded = play_death_effect();
        if (!sounded)
        {
            report_error(sounded.error());
            return false;
        }
    }
    map_ = std::move(candidate);
    skill94_death_commit_ = std::move(commit);
    skill94_death_presented_ = false;
    skill94_death_frame_ = 0;
    skill94_departure_ = departure;
    skill94_departure_wait_ms_ = departure ? 400 : 0;
    skill94_departure_target_ = target;
    battle_->lock_skill94_death(true);
    return true;
}

auto Prologue::begin_damage_area_feedback(unsigned actor, std::shared_ptr<std::vector<DamagePresentation>> targets,
    size_t cursor, std::function<void()> publish, std::function<void()> rollback) -> bool
{
    if (!battle_ || !targets || !publish || actor >= events.units.size() || cursor > targets->size())
    {
        report_error(make_error("Invalid damage feedback transaction"));
        return false;
    }
    if (cursor == 0)
    {
        if (damage_area_baseline_)
        {
            report_error(make_error("Damage feedback transaction already active"));
            return false;
        }
        for (const auto& entry : *targets)
        {
            if (entry.target >= events.units.size())
            {
                report_error(make_error("Invalid damage feedback target"));
                return false;
            }
        }
        damage_area_baseline_ = events;
        damage_area_battle_baseline_ = std::make_unique<Battle>(*battle_);
        damage_area_map_baseline_ = std::make_unique<Map>(map_);
        damage_area_rollback_ = std::move(rollback);
        damage_area_hidden_.clear();
        damage_area_camera_ = { map_.camera_x, map_.camera_y };
    }
    if (cursor == targets->size())
    {
        publish();
        damage_area_baseline_.reset();
        damage_area_battle_baseline_.reset();
        damage_area_map_baseline_.reset();
        damage_area_rollback_ = {};
        damage_area_hidden_.clear();
        if (!synchronous_death_active() && !forced_action_parent_ && suspended_actions_.empty() && !script_hp_baseline_)
        {
            synchronous_death_baseline_.reset();
            death_camera_baseline_.reset();
            death_presentation_commits_.clear();
            death_battle_baseline_.reset();
            death_map_baseline_.reset();
        }
        return true;
    }
    auto relocated = damage_participant(targets->at(cursor).target);
    if (!relocated)
    {
        rollback_synchronous_death();
        set_campaign_blocker(relocated.error().message);
        return false;
    }
    if (targets->at(cursor).resolve)
    {
        auto resolved = targets->at(cursor).resolve(targets->at(cursor));
        if (!resolved || !resolved.value())
        {
            const auto error = resolved ? "Skill target resolution rejected" : resolved.error().message;
            rollback_synchronous_death();
            set_campaign_blocker(error);
            return false;
        }
    }
    auto entry = targets->at(cursor);
    entry.target = unsigned(relocated.value());
    auto next = [this, actor, targets, cursor, publish = std::move(publish)]() mutable
    {
        if (targets->at(cursor).settle)
        {
            auto settled = targets->at(cursor).settle();
            if (!settled || !settled.value())
            {
                const auto error = settled ? "Skill settlement rejected" : settled.error().message;
                rollback_synchronous_death();
                set_campaign_blocker(error);
                return;
            }
        }
        if (targets->at(cursor).killed)
        {
            auto target = damage_participant(targets->at(cursor).target);
            if (!target)
            {
                rollback_synchronous_death();
                set_campaign_blocker(target.error().message);
                return;
            }
            damage_area_hidden_.push_back(targets->at(cursor).target);
        }
        if (!begin_damage_area_feedback(actor, targets, cursor + 1, std::move(publish)))
        {
            rollback_synchronous_death();
            set_campaign_blocker("46618D next feedback rejected; transaction rolled back");
        }
    };
    if (entry.direct_death)
    {
        auto death = [this, entry, next = std::move(next)]() mutable
        {
            if (entry.prepare)
            {
                auto prepared = entry.prepare();
                if (!prepared || !prepared.value())
                {
                    const auto error = prepared ? "Skill preparation rejected" : prepared.error().message;
                    rollback_synchronous_death();
                    set_campaign_blocker(error);
                    return;
                }
            }
            if (!entry.killed)
            {
                next();
                return;
            }
            if (entry.prepare)
            {
                auto& target = events.units[entry.target];
                target.ending_losses = uint16_t(target.ending_losses + 1);
            }
            auto animation = [this, entry, previous = events.units, next = std::move(next)]() mutable
            {
                auto target = events.relocated_unit(previous, entry.target);
                if (!target || !begin_skill94_death(unsigned(target.value()), std::move(next), entry.departure))
                {
                    rollback_synchronous_death();
                    set_campaign_blocker("467AB7 death presentation rejected; transaction rolled back");
                }
            };
            if (!begin_synchronous_death(events.units[entry.target].id, std::move(animation), entry.prepare ? nullptr : &entry.dying, entry.departure))
            {
                rollback_synchronous_death();
                set_campaign_blocker("467AB7 death continuation rejected; transaction rolled back");
            }
        };
        const bool started = battle_->begin_curse33_feedback(actor, entry.target, entry.hp, true, std::move(death));
        if (!started) { rollback_synchronous_death(); }
        return started;
    }
    auto feedback = [this, actor, entry, next = std::move(next)]() mutable
    {
        return battle_->begin_skill94_feedback(actor, entry.target, entry.hp, entry.damage, [this, actor, entry, next = std::move(next)]() mutable
            {
                if (entry.prepare)
                {
                    auto prepared = entry.prepare();
                    if (!prepared || !prepared.value())
                    {
                        const auto error = prepared ? "Skill preparation rejected" : prepared.error().message;
                        rollback_synchronous_death();
                        set_campaign_blocker(error);
                        return;
                    }
                }
                if (entry.killed)
                {
                    if (entry.prepare)
                    {
                        auto& target = events.units[entry.target];
                        target.ending_losses = uint16_t(target.ending_losses + 1);
                    }
                    auto death = [this, entry, previous = events.units, next = std::move(next)]() mutable
                    {
                        auto target = events.relocated_unit(previous, entry.target);
                        if (!target || !begin_skill94_death(unsigned(target.value()), std::move(next), entry.departure))
                        {
                            rollback_synchronous_death();
                            set_campaign_blocker("46618D death feedback rejected; transaction rolled back");
                        }
                    };
                    if (!begin_synchronous_death(events.units[entry.target].id, std::move(death), entry.prepare ? nullptr : &entry.dying, entry.departure))
                    {
                        rollback_synchronous_death();
                        set_campaign_blocker("46618D death continuation rejected; transaction rolled back");
                    }
                }
                else if (entry.revived || entry.reverse)
                {
                    if (!battle_->begin_healing_feedback(actor, entry.target, entry.snapshot, entry.healing, std::move(next)))
                    {
                        rollback_synchronous_death();
                        set_campaign_blocker("46618D healing feedback rejected; transaction rolled back");
                    }
                }
                else
                {
                    next();
                }
            },
            entry.effect, entry.caster_hp, entry.caster_max_hp, entry.reversed_damage);
    };
    if (entry.hit_flash)
    {
        const bool started = battle_->begin_curse33_feedback(actor, entry.target, entry.hp, true,
            [this, feedback = std::move(feedback)]() mutable
            {
                if (!feedback())
                {
                    rollback_synchronous_death();
                    set_campaign_blocker("467804 post-flash damage feedback rejected; transaction rolled back");
                }
            });
        if (!started) { rollback_synchronous_death(); }
        return started;
    }
    const bool started = feedback();
    if (!started) { rollback_synchronous_death(); }
    return started;
}

auto Prologue::frame_presented() -> void
{
    if (temporary_text_) { temporary_text_->frame_presented(); }
    if (travel_map_ && phase_ == Phase::briefing) { briefing_presented_ = true; }
    if (travel_map_) { travel_map_->travel_presented(); }
    if (campaign_defeated() && !defeat_finished()) { defeat_presented_ = true; }
    if (item_presentation_) { item_presentation_->presented = true; }
    if (script_camera_target_) { script_camera_presented_ = true; }
    if (synchronous_death_active() && synchronous_death_stack_->presentation_pending() && !pending_forced_action_ && (!scripted_action_event_ || forced_action_parent_) && !death_camera_wait_ms_ && !script_camera_target_ && !teleport_ && !script_visual_event_ && !script_hp_death_ && !skill94_death_commit_) { death_presentation_presented_ = true; }
    if (growth_active()) { growth_presented_ = true; }
    if (summon_map_) { summon_map_->summon_growth_presented(); }
    map_.invisibility_presented();
    idle_clock_.presented();
    map_.movement_effect_presented();
    if (teleport_)
    {
        teleport_->presented = true;
    }
    if (physical_departure_) { physical_departure_presented_ = true; }
    if (death_location_) { death_location_presented_ = true; }
    if (evacuation_.active())
    {
        evacuation_presented_ = true;
    }
    if (map_.disappearance_active())
    {
        map_.disappearance_presented();
    }
    if (skill94_death_commit_)
    {
        skill94_death_presented_ = true;
    }
    if (battle_)
    {
        battle_->movement_presented();
        battle_->feedback_presented();
    }
    if (battle_intro())
    {
        banner_presentation_.presented();
    }
    if (skill32_visual_)
    {
        skill32_visual_->presented();
    }
    if (skill88_visual_)
    {
        skill88_visual_->presented();
    }
    if (skill94_visual_)
    {
        skill94_visual_->presented();
    }
}

auto Prologue::begin_item_presentation(size_t actor, size_t target, bool tint, std::function<void()> commit) -> Result<bool>
{
    if (!battle_ || item_presentation_ || skill_visual_active() || actor >= events.units.size() || target >= events.units.size() || !commit)
    {
        return Result<bool>::failure(make_error("45024C item presentation unavailable"));
    }
    if (!campaign_) { campaign_.emplace(root_); }
    const auto& unit = events.units[actor];
    const auto& recipient = events.units[target];
    const unsigned direction = Battle::facing({ unit.x, unit.y }, { recipient.x, recipient.y }, unit.direction);
    auto frames = campaign_->try_animation_sequence_length(unit.appearance, 4 + direction);
    if (!frames) { return Result<bool>::failure(frames.error()); }
    auto roster = events.units;
    if (tint && !map_.begin_teleport_arrival(roster, unsigned(target), battle_->turn(), true, animation_elapsed_, 97))
    {
        return Result<bool>::failure(make_error("454ED5 item tint bitmap unavailable"));
    }
    if (tint) { map_.cancel_teleport_arrival(); }
    if (script_effect_audio_)
    {
        auto played = script_effect_audio_(126, 0);
        if (!played)
        {
            map_.cancel_teleport_arrival();
            return Result<bool>::failure(played.error());
        }
    }
    item_presentation_ = ItemPresentation{ actor, target, frames.value(), 0, 0, false, tint, unit, std::move(commit) };
    events.units[actor].animation_action = 1;
    events.units[actor].direction = direction;
    events.units[actor].movement_pose = true;
    events.units[actor].movement_frame = 0;
    return Result<bool>::success(true);
}

auto Prologue::skill_visual_active() const -> bool { return item_presentation_ || skill32_visual_ || skill88_visual_ || skill94_visual_; }

auto Prologue::prepare_skill_camera(int x, int y) -> bool
{
    // 原468BAC先对受术者做42ADC7，再经42B6C3逐格滚屏，之后才捕获法术背景。
    if (!skill_camera_target_)
    {
        if (map_.dialogue_visible(x, y, 0)) { return true; }
        skill_camera_target_ = Battle::Point{ x, y };
    }
    if (!map_.evacuation_camera_step(skill_camera_target_->x, skill_camera_target_->y)) { return false; }
    skill_camera_target_.reset();
    return true;
}

auto Prologue::prepare_invisibility_scratch(const std::vector<Events::Unit>& staged, const std::vector<size_t>& targets) -> Result<Map>
{
    auto prepared = map_;
    prepared.set_army_modes(events.army_modes);
    auto buffers = prepared.prepare_invisibility_buffers(events.units, staged, targets, battle_->turn(), animation_elapsed_);
    if (!buffers) { return Result<Map>::failure(buffers.error()); }
    return Result<Map>::success(std::move(prepared));
}

auto Prologue::commit_invisibility_scratch(Map prepared) -> void { map_ = std::move(prepared); }

auto Prologue::prepare_spirit_sight_background() const -> Result<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>>
{
    auto prepared = map_;
    prepared.set_army_modes(events.army_modes);
    return prepared.sight_background(events.units, battle_->turn(), animation_elapsed_);
}

auto Prologue::prepare_army_reveal_world(bool caster_hostile, bool reject_bitmap_for_test) -> Result<Map>
{
    auto prepared = map_;
    auto modes = events.army_modes.value_or(std::array<uint32_t, 2>{});
    modes[caster_hostile ? 1 : 0] |= 1;
    prepared.set_army_modes(modes);
    auto roster = events.units;
    if (reject_bitmap_for_test)
    {
        auto target = std::find_if(roster.begin(), roster.end(), [&](const auto& unit)
            {
                return unit.hostile() != caster_hostile && (unit.status_flags & 0x80) && !(unit.status_flags & 0x20);
            });
        if (target == roster.end()) { return Result<Map>::failure(make_error("4466FC controlled failure target unavailable")); }
        target->animation_action = 8;
    }
    auto refreshed = prepared.refresh_army_world(roster, !caster_hostile, battle_->turn(), animation_elapsed_);
    if (!refreshed) { return Result<Map>::failure(refreshed.error()); }
    return Result<Map>::success(std::move(prepared));
}

auto Prologue::begin_skill88_visual(unsigned caster, bool healing1, bool sleep2, std::optional<Battle::Point> center, bool blessing3, unsigned statusSkill, std::optional<unsigned> performer, std::optional<unsigned> partner, std::vector<unsigned> targets, std::string* call_error) -> bool
{
    if (call_error) { call_error->clear(); }
    auto reject = [&](const std::string& message)
    {
        if (call_error) { *call_error = message; }
        report_error(make_error(message));
        return false;
    };
    if (statusSkill != 51) { spell_transfer_visual_source_.reset(); }
    auto prepared = Result<Skill88Visual>::success(Skill88Visual{});
    unsigned resource_direction = 0;
    const auto* record = DamageRecords::find(statusSkill);
    if (record && record->dispatch == 4)
    {
        if (caster >= events.units.size() || performer.value_or(caster) >= events.units.size()) { return reject("Directional visual actor or target out of range"); }
        const auto& actor = events.units.at(performer.value_or(caster));
        const auto& target = events.units.at(caster);
        resource_direction = Battle::facing({ actor.x, actor.y }, { target.x, target.y }, actor.direction);
        if (battle_->ai_skill_request() && battle_->ai_skill_request()->direction) { resource_direction = *battle_->ai_skill_request()->direction; }
    }
    if (statusSkill) { prepared = Skill88Visual::create_strengthening_status(root_, statusSkill, resource_direction); }
    else if (sleep2) { prepared = Skill88Visual::create_sleep2(root_); }
    else
    {
        prepared = Skill88Visual::create(root_, healing1, blessing3);
    }

    if (!prepared)
    {
        return reject(prepared.error().message);
    }
    {
        auto visual = std::move(prepared).value();
        skill78_targets_.clear();
        spell_cells_.clear();
        spell_followup_.reset();
        spell_dispatch_ = 0;
        const auto* damage = DamageRecords::find(statusSkill);
        if (damage) { spell_dispatch_ = damage->dispatch; }
        if (statusSkill == 29) { spell_dispatch_ = 7; }
        spell_primary_frames_ = visual.frames().size();
        if (statusSkill == 51)
        {
            auto followup = Skill88Visual::create_strengthening_status(root_, statusSkill, 1);
            if (!followup)
            {
                return reject(followup.error().message);
            }
            spell_followup_ = std::move(followup).value();
            visual.extend_timeline(unsigned(spell_followup_->frames().size()));
        }
        if (statusSkill == 29) { visual.prepend_timeline(7); }
        if (damage && (damage->dispatch == 5 || damage->dispatch == 6 || damage->dispatch == 10))
        {
            auto actor = events.units.at(performer.value_or(caster));
            auto origin = events.units.at(caster);
            if (center)
            {
                origin.x = center->x;
                origin.y = center->y;
            }
            Skills menu(root_);
            Skills::Context context{};
            context.second = damage->second;
            context.computer = battle_->ai_skill_pending();
            context.army_da_nonzero = events.army_modes && (*events.army_modes)[actor.hostile() ? 1 : 0] != 0;
            context.suppress_first = events.flags[8] != 0;
            context.suppress_second = events.flags[9] != 0;
            menu.open(actor, context);
            if (!menu.select_record(statusSkill))
            {
                return reject("AI damage visual learned record unavailable");
            }
            const unsigned areaMode = menu.selected().raw[18];
            if (battle_->ai_skill_request()) { menu.set_ai_direction(battle_->ai_skill_request()->direction); }
            else if (areaMode == 5)
            {
                const auto& target = events.units.at(caster);
                menu.set_ai_direction(Battle::facing({ actor.x, actor.y }, { target.x, target.y }, actor.direction));
            }
            menu.set_area_elevation([&](int x, int y)
                {
                    return battle_->cell({ x, y }).elevation;
                });
            menu.set_area_valid([&](int x, int y)
                {
                    return battle_->skill_area_cell({ x, y });
                });
            if (damage->dispatch == 5)
            {
                spell_cells_.push_back({ actor, 0 });
                if (partner) { spell_cells_.push_back({ events.units.at(*partner), 0 }); }
                auto followup = Skill88Visual::create_strengthening_status(root_, statusSkill, 1);
                if (!followup)
                {
                    return reject(followup.error().message);
                }
                spell_followup_ = std::move(followup).value();
                visual.extend_timeline(unsigned(spell_followup_->frames().size()));
            }
            else
            {
                const bool directional = menu.ai_direction_ && (areaMode == 5 || areaMode == 8);
                // 原403339定向射线从施法者出发，且列表不含中心格。
                const auto& visualOrigin = directional ? actor : origin;
                auto cells = menu.radial_cells(visualOrigin, true);
                if (damage->dispatch == 10 && areaMode != 5)
                {
                    cells.clear();
                    const int side = 2 * int(areaMode) - 1;
                    int startX = origin.x, startY = origin.y - side + 1;
                    for (int row = 0; row < side; ++row)
                    {
                        int x = startX, y = startY;
                        for (int col = 0; col < side; ++col)
                        {
                            if (battle_->skill_area_cell({ x, y })) { cells.emplace_back(x, y); }
                            if (y & 1) { ++x; }
                            ++y;
                        }
                        if (!(startY & 1)) { --startX; }
                        ++startY;
                    }
                }
                if (cells.empty()) { return reject("Damage visual radial cells empty: skill=" + std::to_string(statusSkill)); }
                // 46CE36 skips the center only for area5; 46C860 always skips it.
                size_t first = 0;
                if (!directional && (damage->dispatch == 6 || areaMode == 5)) { first = 1; }
                for (size_t i = first; i < cells.size(); ++i)
                {
                    if (cells[i].first == -1 && cells[i].second == -1) { continue; }
                    auto anchor = visualOrigin;
                    anchor.x = cells[i].first;
                    anchor.y = cells[i].second;
                    size_t start = (i - first) * 2;
                    if (damage->dispatch == 6) { start = ((i - first) / 4) * spell_primary_frames_; }
                    spell_cells_.push_back({ anchor, start });
                }
                if (spell_cells_.empty()) { return reject("Damage visual anchors empty: skill=" + std::to_string(statusSkill)); }
                if (damage->dispatch == 10)
                {
                    for (size_t i = 0; i < spell_cells_.size(); ++i)
                    {
                        for (size_t j = i + 1; j < spell_cells_.size(); ++j)
                        {
                            if (spell_cells_[j].anchor.y < spell_cells_[i].anchor.y) { std::swap(spell_cells_[i], spell_cells_[j]); }
                        }
                    }
                }
                size_t tail = (cells.size() - first - 1) * 2;
                if (damage->dispatch == 6) { tail = ((cells.size() - first - 1) / 4) * spell_primary_frames_; }
                visual.extend_timeline(unsigned(tail));
            }
        }
        if (damage && damage->dispatch == 8) { visual.extend_timeline(14); }
        if (statusSkill == 78 || (DamageRecords::find(statusSkill) && DamageRecords::find(statusSkill)->dispatch == 9))
        {
            if (targets.empty()) { return reject("Damage visual targets empty: skill=" + std::to_string(statusSkill)); }
            for (size_t i = 0; i < targets.size(); ++i)
            {
                for (size_t j = i + 1; j < targets.size(); ++j)
                {
                    if (events.units[targets[j]].y < events.units[targets[i]].y) { std::swap(targets[i], targets[j]); }
                }
            }
            skill78_targets_ = std::move(targets);
            skill78_frame_count_ = visual.frames().size();
            // 46CB41 -> 46D072(arg8=2): next target starts after three presented ticks.
            visual.extend_timeline(unsigned((skill78_targets_.size() - 1) * 3));
        }
        if (statusSkill == 29)
        {
            spell_shake_source_ = map_.draw();
            map_.draw_units(spell_shake_source_, events.units, battle_->turn());
        }
        auto background = prepare_visual_background([&](Map& map)
            {
                return map.skill88_background(events.units, battle_->turn(), performer.value_or(caster), visual.tint_amount(), visual.tint_source(), partner);
            },
            statusSkill == 29);
        if (!background)
        {
            return reject(background.error().message);
        }
        skill32_background_ = std::move(background).value();
        spell_shake_frame_ = spell_shake_source_;
        spell_shake_cursor_ = -1;
        skill32_target_ = record && record->dispatch == 4 ? performer.value_or(caster) : caster;
        skill_area_center_ = (sleep2 || blessing3 || statusSkill == 29 || statusSkill == 18 || statusSkill == 40 || DamageRecords::find(statusSkill) || AbilityBuffs::find(statusSkill) || TimedBuffs::find(statusSkill) || statusSkill == 8 || statusSkill == 12 || statusSkill == 35 || statusSkill == 39 || statusSkill == 48 || statusSkill == 56 || statusSkill == 60 || statusSkill == 4 || statusSkill == 6 || statusSkill == 9 || statusSkill == 13 || statusSkill == 15 || statusSkill == 53 || statusSkill == 34 || statusSkill == 38 || statusSkill == 54 || statusSkill == 96) ? center : std::nullopt;
        skill88_visual_ = std::move(visual);
        if (record && record->dispatch == 4) { skill_area_center_.reset(); }
        std::vector<ActionAudioCues::Cue> cues;
        if (damage && statusSkill <= skill_effect_sounds_.size())
        {
            const auto sound = skill_effect_sounds_[statusSkill - 1];
            // 原46D072：arg8=2时每三次已呈现推进启动下一目标，并再次播同视觉声音。
            if (damage->dispatch == 9)
            {
                for (size_t i = 0; i < skill78_targets_.size(); ++i) { cues.push_back({ i * 3, sound }); }
            }
            else if (damage->dispatch == 6)
            {
                size_t previous = size_t(-1);
                for (const auto& cell : spell_cells_)
                {
                    if (cell.start != previous)
                    {
                        cues.push_back({ cell.start, sound });
                        previous = cell.start;
                    }
                }
            }
            else if (damage->dispatch == 10)
            {
                for (const auto& cell : spell_cells_) { cues.push_back({ cell.start, sound }); }
            }
            else if (damage->dispatch == 5 && statusSkill <= skill_followup_sounds_.size())
            {
                cues.push_back({ 0, sound });
                cues.push_back({ spell_primary_frames_, skill_followup_sounds_[statusSkill - 1] });
            }
            else if (damage->dispatch == 7)
            {
                cues.push_back({ 0, sound });
                cues.push_back({ 7, sound });
            }
            else if (damage->dispatch == 8)
            {
                cues.push_back({ 0, sound });
                cues.push_back({ spell_primary_frames_, sound });
            }
            else if (damage->dispatch == 0 || damage->dispatch == 1 || damage->dispatch == 4) { cues.push_back({ 0, sound }); }
        }
        if (statusSkill == 51 && statusSkill <= skill_followup_sounds_.size())
        {
            cues.push_back({ 0, skill_effect_sounds_[statusSkill - 1] });
            cues.push_back({ spell_primary_frames_, skill_followup_sounds_[statusSkill - 1] });
        }
        if (statusSkill == 29 && statusSkill <= skill_effect_sounds_.size())
        {
            const auto sound = skill_effect_sounds_[statusSkill - 1];
            cues.push_back({ 0, sound });
            cues.push_back({ 7, sound });
        }
        if (!damage && statusSkill != 29 && statusSkill != 51)
        {
            unsigned skill = statusSkill;
            if (!skill)
            {
                skill = 88;
                if (healing1) { skill = 1; }
                else if (sleep2) { skill = 2; }
                else if (blessing3) { skill = 3; }
            }
            if (skill <= skill_effect_sounds_.size()) { cues.push_back({ 0, skill_effect_sounds_[skill - 1] }); }
        }
        skill_audio_cues_.begin(std::move(cues));
        if (script_effect_audio_)
        {
            auto played = skill_audio_cues_.advance(0, script_effect_audio_);
            if (!played) { report_error(played.error()); }
        }
        return true;
    }
}

auto Prologue::skill94_visual_frame() const -> int { return skill94_visual_ ? int(skill94_visual_->frame()) : -1; }

auto Prologue::begin_skill94_visual(unsigned caster, unsigned target) -> bool
{
    auto prepared = Skill94Visual::create(root_);
    if (!prepared)
    {
        report_error(prepared.error());
        return false;
    }
    {
        auto visual = std::move(prepared).value();
        auto background = prepare_visual_background([&](Map& map)
            {
                return map.skill32_background(events.units, battle_->turn(), caster, target, 233, 35);
            });
        if (!background)
        {
            report_error(background.error());
            return false;
        }
        skill32_background_ = std::move(background).value();
        skill32_target_ = target;
        skill94_visual_ = std::move(visual);
        play_skill_effect(94);
        return true;
    }
}

auto Prologue::skill32_visual_active() const -> bool { return skill32_visual_.has_value(); }

auto Prologue::skill32_visual_error() const -> const std::string& { return skill32_visual_error_; }

auto Prologue::skill32_visual_frame() const -> int { return skill32_visual_ ? int(skill32_visual_->frame()) : -1; }

auto Prologue::skill88_visual_frame() const -> int { return skill88_visual_ ? int(skill88_visual_->frame()) : -1; }

auto Prologue::begin_skill32_visual(unsigned caster, unsigned target, bool curse33, std::string* call_error) -> bool
{
    std::string error;
    if (skill32_visual_ || caster >= events.units.size() || target >= events.units.size())
    {
        error = skill32_visual_ ? "visual already active" : "caster or target index out of range";
        skill32_visual_error_ = error;
        if (call_error) { *call_error = error; }
        return false;
    }
    const std::string context = "visual_family=32 caster_index=" + std::to_string(caster) + " caster_id=" + std::to_string(events.units.at(caster).id)
        + " target_index=" + std::to_string(target) + " target_id=" + std::to_string(events.units.at(target).id);
    auto prepared = curse33 ? Skill32Visual::create_curse33(root_) : Skill32Visual::create(root_);
    if (!prepared)
    {
        error = context + " stage=resource " + prepared.error().message;
        skill32_visual_error_ = error;
        if (call_error) { *call_error = error; }
        report_error(prepared.error());
        return false;
    }
    {
        auto visual = std::move(prepared).value();
        auto background = prepare_visual_background([&](Map& map)
            {
                return curse33 ? map.skill32_background(events.units, battle_->turn(), caster, target, 0, 0) : map.skill32_background(events.units, battle_->turn(), caster, target);
            });
        if (!background)
        {
            error = context + " stage=background " + background.error().message;
            skill32_visual_error_ = error;
            if (call_error) { *call_error = error; }
            report_error(background.error());
            return false;
        }
        skill32_background_ = std::move(background).value();
        skill32_target_ = target;
        skill32_visual_ = std::move(visual);
        play_skill_effect(curse33 ? 33u : 32u);
        return true;
    }
}

auto Prologue::showing_objectives() const -> bool { return phase_ == Phase::objectives; }

auto Prologue::diagnostic_phase() const -> int { return int(phase_); }

auto Prologue::diagnostic_event() const -> size_t { return event_; }

auto Prologue::diagnostic_line() const -> size_t { return line_; }

auto Prologue::set_small_font(bool enabled) -> void
{
    if (small_font_ != enabled)
    {
        small_font_ = enabled;
        if (phase_ == Phase::dialogue || phase_ == Phase::choice || phase_ == Phase::branch || phase_ == Phase::flag_dialogue)
        {
            prepare();
        }
    }
}

auto Prologue::enable_text_animation(unsigned delay) -> void
{
    message_delay_ = delay;
    if (text_animation_)
    {
        return;
    }
    text_animation_ = true;
    if (phase_ == Phase::campaign_dialogue || phase_ == Phase::dialogue || phase_ == Phase::choice || phase_ == Phase::branch || phase_ == Phase::flag_dialogue)
    {
        prepare();
    }
}

auto Prologue::text_revealing() const -> bool { return text_animation_ && (phase_ == Phase::campaign_dialogue || phase_ == Phase::dialogue || phase_ == Phase::branch || phase_ == Phase::flag_dialogue) && !pages_.empty() && revealed_glyphs_ < pages_.at(page_).size(); }

auto Prologue::revealed_glyphs() const -> size_t { return revealed_glyphs_; }

auto Prologue::reveal_text() -> void
{
    if (!dialogue_scrolling() && text_revealing())
    {
        revealed_glyphs_ = pages_.at(page_).size();
    }
}

auto Prologue::tick(unsigned milliseconds) -> void
{
    if (growth_active())
    {
        if (growth_presented_) { growth_elapsed_ += milliseconds; }
        unsigned delay = 1200;
        if (experience_notice() > 0) { delay = 900; }
        if (learning_notice()) { delay = 2500; }
        if (growth_elapsed_ >= delay) { confirm_growth(); }
        return;
    }
    auto result = try_tick(milliseconds);
    if (result)
    {
        return;
    }
    rollback_teleport();
    rollback_synchronous_death();
    report_error(result.error());
    campaign_blocker_ = result.error().message;
    if (phase_ != Phase::battle)
    {
        phase_ = Phase::campaign_blocked;
    }
}

auto Prologue::try_tick(unsigned milliseconds) -> Result<bool>
{
    if (imported_preview_)
    {
        animation_elapsed_ += milliseconds;
        return Result<bool>::success(true);
    }
    if (travel_map_ && !travel_map_->travel_done())
    {
        if (!presentation_driven_) { travel_map_->travel_presented(); }
        travel_map_->tick_travel(milliseconds);
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::briefing && !travel_map_ && std::none_of(briefing_page_.begin(), briefing_page_.end(), [](uint8_t value)
            {
                return value > 0x80;
            }))
    {
        return try_advance();
    }
    if (travel_map_ && phase_ == Phase::briefing)
    {
        if (presentation_driven_ && !briefing_presented_) { return Result<bool>::success(true); }
        briefing_elapsed_ += milliseconds;
        if (briefing_visible_ < briefing_page_.size())
        {
            if (briefing_elapsed_ >= message_delay_ * 10)
            {
                const auto c = briefing_page_[briefing_visible_++];
                if (c > 128 && briefing_visible_ < briefing_page_.size()) { ++briefing_visible_; }
                briefing_elapsed_ = 0;
                briefing_presented_ = false;
            }
        }
        else if (briefing_elapsed_ >= 500)
        {
            return try_advance();
        }
        return Result<bool>::success(true);
    }
    death_camera_wait_ms_ -= std::min(death_camera_wait_ms_, milliseconds);
    if (script_camera_target_)
    {
        if (!script_camera_presented_) { return Result<bool>::success(true); }
        script_camera_presented_ = false;
        if (!map_.evacuation_camera_step(script_camera_target_->x, script_camera_target_->y)) { return Result<bool>::success(true); }
        script_camera_target_.reset();
        if (synchronous_death_active()) { return Result<bool>::success(true); }
    }
    if (campaign_defeated() && !defeat_finished())
    {
        defeat_clock_ += milliseconds;
        if (defeat_presented_ && defeat_clock_ >= defeat_interval_)
        {
            ++defeat_frame_;
            defeat_clock_ = 0;
            defeat_presented_ = false;
        }
        return Result<bool>::success(true);
    }
    if (temporary_text_)
    {
        temporary_text_->tick(milliseconds);
        if (!temporary_text_->done()) { return Result<bool>::success(true); }
        auto restored = music_audio_(0);
        if (restored) { restored = music_audio_(temporary_restore_music_); }
        if (!restored) { return restored; }
        current_script_music_ = temporary_restore_music_;
        bool resume_script = temporary_event_ < events.event_count();
        if (resume_script) { events.complete(temporary_event_); }
        temporary_text_.reset();
        if (settled_next_stage_) { return continue_victory_media(); }
        if (resume_script)
        {
            if (battle_ && !story_stage()) { dispatch_campaign(); }
            else
            {
                dispatch_story();
            }
        }
        return Result<bool>::success(true);
    }
    if (temporary_movie_)
    {
        temporary_movie_elapsed_ += milliseconds;
        if (temporary_movie_elapsed_ < temporary_movie_->delay) { return Result<bool>::success(true); }
        temporary_movie_elapsed_ %= temporary_movie_->delay;
        auto frame = temporary_movie_->try_next(temporary_movie_frame_);
        if (!frame) { return Result<bool>::failure(frame.error()); }
        if (!frame.value())
        {
            cancel_temporary_text();
        }
        return Result<bool>::success(true);
    }
    if (deployment_requested_) { return Result<bool>::success(true); }
    if (item_presentation_)
    {
        auto& item = *item_presentation_;
        if (!item.presented) { return Result<bool>::success(true); }
        item.presented = false;
        item.elapsed += std::min(milliseconds, 190u);
        if (!item.step)
        {
            if (item.elapsed < 120) { return Result<bool>::success(true); }
            item.elapsed = 0;
            if (++events.units[item.actor].movement_frame < item.frames) { return Result<bool>::success(true); }
            events.units[item.actor] = item.before;
            item.step = 1;
            if (item.tint)
            {
                if (!map_.begin_teleport_arrival(events.units, unsigned(item.target), battle_->turn(), true, animation_elapsed_, 97))
                {
                    item_presentation_.reset();
                    return Result<bool>::failure(make_error("454ED5 item tint failed before publication"));
                }
                return Result<bool>::success(true);
            }
        }
        if (item.tint)
        {
            map_.teleport_arrival_presented();
            map_.tick_teleport_arrival(milliseconds);
            if (map_.teleport_arrival_active()) { return Result<bool>::success(true); }
        }
        auto commit = std::move(item.commit);
        item_presentation_.reset();
        commit();
        return Result<bool>::success(true);
    }
    if (pending_forced_action_)
    {
        // Stack和物攻回调已退出后再挂起，避免移动正在执行的父帧。
        const auto [event, actor] = *pending_forced_action_;
        pending_forced_action_.reset();
        if (!synchronous_death_active() || !battle_->can_suspend_for_scripted_action())
        {
            rollback_synchronous_death();
            return Result<bool>::failure(make_error("Script forced action suspension unavailable"));
        }
        suspended_actions_.push_back({ std::make_unique<Battle>(*battle_), std::move(forced_action_parent_),
            std::move(physical_death_baseline_), physical_death_camera_, scripted_action_event_ });
        physical_death_baseline_.reset();
        physical_death_camera_.reset();
        forced_action_parent_ = std::make_unique<SuspendedDeath>(SuspendedDeath{
            std::move(*synchronous_death_stack_), std::move(synchronous_death_return_), synchronous_death_phase_ });
        synchronous_death_stack_.reset();
        synchronous_death_return_ = {};
        battle_->suspend_for_scripted_action();
        if (events.units.at(actor).appearance == 141 || events.units.at(actor).appearance == 107)
        {
            auto played = script_effect_audio_(events.units.at(actor).appearance == 141 ? 117u : 129u, 0);
            if (!played)
            {
                rollback_synchronous_death();
                return Result<bool>::failure(played.error());
            }
        }
        battle_->set_hostile_resources(events);
        if (!battle_->begin_scripted_action(events.units, actor))
        {
            rollback_synchronous_death();
            return Result<bool>::failure(make_error("Nested script forced action rejected"));
        }
        const auto flags = events.flags;
        events.complete(event);
        events.flags = flags;
        scripted_action_event_ = event;
        death_presentation_presented_ = false;
        phase_ = Phase::automatic_actions;
    }
    if (scripted_action_event_ && synchronous_death_active() && !forced_action_parent_ && phase_ == Phase::automatic_actions)
    {
        forced_action_parent_ = std::make_unique<SuspendedDeath>(SuspendedDeath{
            std::move(*synchronous_death_stack_), std::move(synchronous_death_return_), synchronous_death_phase_ });
        synchronous_death_stack_.reset();
        synchronous_death_return_ = {};
    }
    if (script_hp_death_) { return start_scripted_hp_death(); }
    if (!skill94_death_commit_ && synchronous_death_active() && synchronous_death_stack_->presentation_pending() && phase_ == Phase::battle && death_presentation_presented_)
    {
        continue_synchronous_death();
        return Result<bool>::success(true);
    }
    if (summon_publish_)
    {
        auto image = summon_map_->draw();
        auto rendered = summon_map_->try_draw_units(image, summon_roster_, battle_->turn(), animation_elapsed_);
        if (!rendered)
        {
            summon_map_.reset();
            summon_roster_.clear();
            summon_publish_ = {};
            return Result<bool>::failure(rendered.error());
        }
        const auto summoned = summon_map_->summon_growth_target();
        summon_map_->tick_summon_growth();
        if (!summon_map_->summon_growth_active())
        {
            if (summoned)
            {
                auto& unit = summon_roster_.at(*summoned);
                unit.status_flags &= ~uint32_t(8);
                unit.action_state = 2;
                auto finalFrame = summon_map_->draw();
                auto restored = summon_map_->try_draw_units(finalFrame, summon_roster_, battle_->turn(), 0);
                if (!restored)
                {
                    summon_map_.reset();
                    summon_roster_.clear();
                    summon_publish_ = {};
                    return Result<bool>::failure(restored.error());
                }
            }
            auto publish = std::move(summon_publish_);
            summon_publish_ = {};
            map_ = std::move(*summon_map_);
            summon_map_.reset();
            summon_roster_.clear();
            publish();
        }
        return Result<bool>::success(true);
    }
    if (map_.invisibility_present_pending()) { return Result<bool>::success(true); }
    configure_teleport();
    if (teleport_)
    {
        auto& t = *teleport_;
        auto& roster = spell_transfer_publish_ ? spell_transfer_roster_ : events.units;
        auto& u = roster.at(t.target);
        if (t.phase == 3 && spell_transfer_final_failure_for_test_)
        {
            u.animation_action = 8;
            spell_transfer_final_failure_for_test_ = false;
        }
        if (t.phase >= 2)
        {
            auto frame = map_.draw();
            auto rendered = map_.try_draw_units(frame, roster, battle_->turn(), t.pose_time);
            if (!rendered)
            {
                rollback_teleport();
                return Result<bool>::failure(rendered.error());
            }
        }
        if (!t.presented)
        {
            return Result<bool>::success(true);
        }
        t.presented = false;
        if (t.phase == 0)
        {
            if (!map_.evacuation_visible(u.x, u.y) && !map_.evacuation_camera_step(u.x, u.y))
            {
                return Result<bool>::success(true);
            }
            u.action_state = 1;
            if (t.scripted)
            {
                if (!script_effect_audio_)
                {
                    rollback_teleport();
                    return Result<bool>::failure(make_error("Script teleport sound adapter unavailable"));
                }
                auto played = script_effect_audio_(104, 0);
                if (!played)
                {
                    rollback_teleport();
                    return Result<bool>::failure(played.error());
                }
                if (!map_.begin_teleport_arrival(roster, t.target, battle_->turn(), true, t.pose_time, 194))
                {
                    rollback_teleport();
                    return Result<bool>::failure(make_error("Script teleport departure bitmap unavailable"));
                }
                t.phase = 4;
                return Result<bool>::success(true);
            }
            if (!spell_transfer_publish_ && events.movement_class(u) == 2 && script_effect_audio_)
            {
                auto played = script_effect_audio_(104, 0);
                if (!played)
                {
                    rollback_teleport();
                    return Result<bool>::failure(played.error());
                }
            }
            t.phase = 1;
            return Result<bool>::success(true);
        }
        if (t.phase == 4)
        {
            map_.teleport_arrival_presented();
            map_.tick_teleport_arrival(milliseconds);
            if (!map_.teleport_arrival_active()) { t.phase = 1; }
            return Result<bool>::success(true);
        }
        if (t.phase == 1)
        {
            if (!map_.evacuation_visible(t.destination.x, t.destination.y) && !map_.evacuation_camera_step(t.destination.x, t.destination.y))
            {
                return Result<bool>::success(true);
            }
            u.x = t.destination.x;
            u.y = t.destination.y;
            // 45DB10 keeps2D=1 throughout454ED5, restoring it only after arrival.
            u.action_state = 1;
            if ((t.scripted || (!spell_transfer_publish_ && events.movement_class(u) == 2)) && script_effect_audio_)
            {
                auto played = script_effect_audio_(104, 0);
                if (!played)
                {
                    rollback_teleport();
                    return Result<bool>::failure(played.error());
                }
            }
            if (!map_.begin_teleport_arrival(roster, t.target, battle_->turn(), false, t.pose_time))
            {
                rollback_teleport();
                return Result<bool>::failure(make_error("454ED5 original bitmap unavailable"));
            }
            t.phase = 2;
            return Result<bool>::success(true);
        }
        if (t.phase == 2)
        {
            map_.teleport_arrival_presented();
            map_.tick_teleport_arrival(milliseconds);
            if (map_.teleport_arrival_active())
            {
                return Result<bool>::success(true);
            }
            // 45DC00 presents the restored, untinted AD before restoring2D.
            t.phase = 3;
            return Result<bool>::success(true);
        }
        u.action_state = t.action;
        auto finalFrame = map_.draw();
        auto refreshed = map_.try_draw_units(finalFrame, roster, battle_->turn(), t.pose_time);
        if (!refreshed)
        {
            rollback_teleport();
            return Result<bool>::failure(refreshed.error());
        }
        if (!spell_transfer_publish_) { battle_->finish_teleport(); }
        auto publish = std::move(spell_transfer_publish_);
        spell_transfer_publish_ = {};
        teleport_.reset();
        teleport_baseline_.reset();
        teleport_battle_baseline_.reset();
        teleport_map_baseline_.reset();
        spell_transfer_roster_.clear();
        if (publish) { publish(); }
        return Result<bool>::success(true);
    }
    if (death_location_)
    {
        if (!death_location_presented_) { return Result<bool>::success(true); }
        death_location_presented_ = false;
        death_location_ms_ -= std::min(milliseconds, death_location_ms_);
        if (!death_location_ms_)
        {
            death_location_.reset();
            synchronous_death_stack_->finish_location_notice(events);
            continue_synchronous_death();
        }
        return Result<bool>::success(true);
    }
    if (evacuation_.active())
    {
        if (!evacuation_presented_)
        {
            return Result<bool>::success(true);
        }
        evacuation_presented_ = false;
        auto target = evacuation_.target();
        if (!target)
        {
            return Result<bool>::failure(make_error("Missing evacuation role"));
        }
        const auto& u = events.units.at(*target);
        if (!evacuation_camera_done_)
        {
            bool done = map_.evacuation_camera_step(u.x, u.y);
            if (map_.evacuation_visible(u.x, u.y))
            {
                ++evacuation_visible_steps_;
            }
            evacuation_camera_done_ = done || evacuation_visible_steps_ == 4;
            return Result<bool>::success(true);
        }
        evacuation_.presented(events);
        auto selection = evacuation_.try_select(events);
        if (!selection)
        {
            return Result<bool>::failure(selection.error());
        }
        if (auto next = selection.value())
        {
            const auto& role = events.units.at(*next);
            evacuation_camera_done_ = map_.evacuation_visible(role.x, role.y);
            evacuation_visible_steps_ = 0;
            return Result<bool>::success(true);
        }
        evacuation_.finish(events);
        synchronous_death_stack_->finish_evacuation(events);
        continue_synchronous_death();
        return Result<bool>::success(true);
    }
    if (physical_departure_)
    {
        if (!physical_departure_presented_) { return Result<bool>::success(true); }
        physical_departure_presented_ = false;
        if (physical_departure_notice_ms_)
        {
            physical_departure_notice_ms_ -= std::min(milliseconds, physical_departure_notice_ms_);
            return Result<bool>::success(true);
        }
        map_.teleport_arrival_presented();
        map_.tick_teleport_arrival(milliseconds);
        if (!map_.teleport_arrival_active())
        {
            auto target = *physical_departure_;
            physical_departure_.reset();
            finish_physical_death(target, true);
        }
        return Result<bool>::success(true);
    }
    if (skill94_death_commit_)
    {
        if (!skill94_death_presented_)
        {
            return Result<bool>::success(true);
        }
        bool done = false;
        if (skill94_departure_)
        {
            skill94_death_presented_ = false;
            if (skill94_departure_wait_ms_)
            {
                skill94_departure_wait_ms_ -= std::min(milliseconds, skill94_departure_wait_ms_);
                return Result<bool>::success(true);
            }
            map_.teleport_arrival_presented();
            map_.tick_teleport_arrival(milliseconds);
            done = !map_.teleport_arrival_active();
        }
        else
        {
            map_.tick_disappearance(milliseconds);
            done = map_.disappearance_finished();
        }
        if (done)
        {
            auto commit = std::move(skill94_death_commit_);
            skill94_death_commit_ = {};
            skill94_departure_ = false;
            battle_->lock_skill94_death(false);
            commit();
        }
        else if (!skill94_departure_ && map_.disappearance_frame() != skill94_death_frame_)
        {
            skill94_death_frame_ = map_.disappearance_frame();
            skill94_death_presented_ = false;
        }
        return Result<bool>::success(true);
    }
    if (skill94_visual_)
    {
        skill94_visual_->tick(milliseconds, true);
        if (skill94_visual_->done())
        {
            skill94_visual_.reset();
            skill32_background_.clear();
            visual_slices_.clear();
        }
        return Result<bool>::success(true);
    }
    if (skill88_visual_)
    {
        skill88_visual_->tick(milliseconds, true);
        if (!skill88_visual_->done() && script_effect_audio_)
        {
            auto played = skill_audio_cues_.advance(skill88_visual_->frame(), script_effect_audio_);
            if (!played) { return played; }
        }
        if (skill88_visual_->done())
        {
            skill_audio_cues_.cancel();
            skill88_visual_.reset();
            skill32_background_.clear();
            visual_slices_.clear();
            wide_shake_frame_.clear();
            if (script_visual_event_)
            {
                const size_t event = *script_visual_event_;
                script_visual_event_.reset();
                if (synchronous_death_active()) { death_presentation_presented_ = true; }
                else if (events.line_count(event))
                {
                    event_ = event;
                    line_ = 0;
                    phase_ = Phase::flag_dialogue;
                    if (!prepare()) { return Result<bool>::failure(make_error("Scripted visual dialogue unavailable")); }
                }
                else
                {
                    events.complete(event);
                    dispatch_story();
                }
            }
        }
        return Result<bool>::success(true);
    }
    if (skill32_visual_)
    {
        skill32_visual_->tick(milliseconds, true);
        if (skill32_visual_->done())
        {
            skill32_visual_.reset();
            skill32_background_.clear();
            visual_slices_.clear();
        }
        return Result<bool>::success(true);
    }
    if (ending_)
    {
        ending_->tick(milliseconds);
        return Result<bool>::success(true);
    }
    if (restored_story_pending_)
    {
        restored_story_pending_ = false;
        dispatch_story();
        return Result<bool>::success(true);
    }
    sync_event_flags();
    animation_elapsed_ += milliseconds;
    if (!presentation_driven_) { idle_clock_.presented(); }
    idle_clock_.tick(milliseconds);
    map_.set_idle_pose_time(idle_clock_.pose_time());
    if (phase_ == Phase::story_movement)
    {
        if (story_group_)
        {
            story_group_->tick(*battle_, milliseconds);
            story_group_->apply(events.units);
            if (story_group_->active())
            {
                return Result<bool>::success(true);
            }
            if (!story_group_->draw_completed())
            {
                for (size_t unit : story_group_units_)
                {
                    story_hidden_units_.push_back(unit);
                }
            }
            story_group_.reset();
            story_group_units_.clear();
            if (story_movement_return_ == Phase::story_ready)
            {
                dispatch_story();
            }
            else
            {
                phase_ = story_movement_return_;
                dispatch_campaign();
            }
            return Result<bool>::success(true);
        }
        story_movement_->tick(*battle_, milliseconds);
        auto& role = events.units.at(story_movement_unit_);
        story_movement_->apply(role);
        if (story_movement_follow_)
        {
            map_.center(role.x, role.y);
        }
        if (story_movement_->active())
        {
            return Result<bool>::success(true);
        }
        story_movement_.reset();
        if (synchronous_death_active())
        {
            phase_ = Phase::battle;
            synchronous_death_stack_->finish_presentation();
            continue_synchronous_death();
            return Result<bool>::success(true);
        }
        event_ = story_movement_event_;
        line_ = 0;
        if (events.line_count(event_))
        {
            phase_ = Phase::flag_dialogue;
            prepare();
            return Result<bool>::success(true);
        }
        events.complete(event_);
        dispatch_story();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::story_disappearance)
    {
        map_.tick_disappearance(milliseconds);
        if (!map_.disappearance_finished())
        {
            return Result<bool>::success(true);
        }
        if (role_removal_pending_)
        {
            role_removal_pending_ = false;
            if (!apply_scripted_control(story_disappearance_event_))
            {
                return Result<bool>::success(true);
            }
            event_ = story_disappearance_event_;
            line_ = 0;
            if (events.line_count(event_))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return Result<bool>::success(true);
            }
            events.complete(event_);
            dispatch_story();
            return Result<bool>::success(true);
        }
        events.units.at(story_disappearance_unit_).status_flags &= ~0x80u;
        next_story_disappearance();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::story_wait)
    {
        story_wait_ms_ -= std::min(story_wait_ms_, milliseconds);
        if (story_wait_ms_)
        {
            return Result<bool>::success(true);
        }
        if (events.line_count(story_wait_event_))
        {
            event_ = story_wait_event_;
            line_ = 0;
            phase_ = Phase::flag_dialogue;
            prepare();
            return Result<bool>::success(true);
        }
        events.complete(story_wait_event_);
        if (scripted_battle_return_) { phase_ = *scripted_battle_return_; }
        dispatch_story();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::story_animation)
    {
        story_pose_elapsed_ += milliseconds;
        if (story_turning_)
        {
            if (story_pose_elapsed_ < 50)
            {
                return Result<bool>::success(true);
            }
            story_turning_ = false;
            story_pose_elapsed_ = 0;
            for (const auto& pose : story_poses_)
            {
                auto& unit = events.units.at(pose.unit);
                unit.animation_action = pose.action;
                unit.movement_frame = 0;
            }
            return Result<bool>::success(true);
        }
        if (story_pose_elapsed_ < 120)
        {
            return Result<bool>::success(true);
        }
        story_pose_elapsed_ = 0;
        bool active = false;
        for (const auto& pose : story_poses_)
        {
            auto& unit = events.units.at(pose.unit);
            if (unit.movement_frame + 1 < pose.frames)
            {
                ++unit.movement_frame;
                active = true;
            }
        }
        if (active)
        {
            return Result<bool>::success(true);
        }
        for (const auto& pose : story_poses_)
        {
            auto& unit = events.units.at(pose.unit);
            unit.action_state = pose.action_state;
            unit.animation_action = 0;
            unit.movement_pose = false;
            unit.movement_frame = 0;
        }
        story_poses_.clear();
        if (story_animation_event_)
        {
            size_t event = *story_animation_event_;
            story_animation_event_.reset();
            if (synchronous_death_active())
            {
                phase_ = Phase::battle;
                synchronous_death_stack_->finish_presentation();
                continue_synchronous_death();
                return Result<bool>::success(true);
            }
            event_ = event;
            line_ = 0;
            if (events.line_count(event))
            {
                phase_ = Phase::flag_dialogue;
                prepare();
                return Result<bool>::success(true);
            }
            events.complete(event);
        }
        dispatch_story();
        return Result<bool>::success(true);
    }
    if (!dialogue_camera_target_ && text_revealing())
    {
        text_elapsed_ += milliseconds;
        // 41D01C resets its timer after every presented glyph; long frames do not catch up.
        const auto& glyph = pages_.at(page_).at(revealed_glyphs_);
        const auto delay = glyph.default_delay ? message_delay_ : glyph.delay;
        if (text_elapsed_ >= delay * 10)
        {
            ++revealed_glyphs_;
            text_elapsed_ = 0;
        }
    }
    if (dialogue_camera_target_)
    {
        auto [x, y] = *dialogue_camera_target_;
        map_.camera_x += std::clamp(x - map_.camera_x, -32, 32);
        map_.camera_y += std::clamp(y - map_.camera_y, -16, 16);
        // 42B461 counts successful visibility checks; failures do not reset the count.
        if (map_.dialogue_visible(dialogue_camera_subject_.first, dialogue_camera_subject_.second, 0))
        {
            ++dialogue_visible_steps_;
        }
        if (dialogue_visible_steps_ == 4 || (map_.camera_x == x && map_.camera_y == y))
        {
            dialogue_camera_target_.reset();
        }
    }
    if (scripted_action_event_ && computer_actions())
    {
        const int previous_actor = battle_->moving_unit();
        const bool done = battle_->tick_hostile_actions(events.units, milliseconds);
        if (prestrike_presentation_ || phase_ == Phase::campaign_blocked) { return Result<bool>::success(true); }
        const int actor = battle_->moving_unit() >= 0 ? battle_->moving_unit() : previous_actor;
        if (actor >= 0 && !battle_->ai_skill_pending())
        {
            auto poses = battle_->render_units(events.units);
            const auto& pose = poses.at(size_t(actor));
            map_.movement_camera(pose.x, pose.y);
        }
        if (!done) { return Result<bool>::success(true); }
        const auto event = *scripted_action_event_;
        scripted_action_event_.reset();
        phase_ = Phase::battle;
        if (forced_action_parent_)
        {
            auto parent = std::move(forced_action_parent_);
            if (!suspended_actions_.empty())
            {
                auto action = std::move(suspended_actions_.back());
                suspended_actions_.pop_back();
                battle_->resume_scripted_action(*action.battle);
                forced_action_parent_ = std::move(action.parent);
                physical_death_baseline_ = std::move(action.physical_baseline);
                physical_death_camera_ = action.physical_camera;
                scripted_action_event_ = action.event;
            }
            synchronous_death_stack_ = std::move(parent->stack);
            synchronous_death_return_ = std::move(parent->resume);
            synchronous_death_phase_ = parent->phase;
            battle_->lock_skill94_death(true);
            death_presentation_presented_ = true;
            continue_synchronous_death();
            return Result<bool>::success(true);
        }
        if (events.line_count(event))
        {
            event_ = event;
            line_ = 0;
            script_return_ = Phase::battle;
            phase_ = story_stage() ? Phase::flag_dialogue : Phase::campaign_dialogue;
            if (!prepare()) { return Result<bool>::failure(make_error("Script forced action dialogue unavailable")); }
        }
        else
        {
            events.complete(event);
            if (story_stage()) { dispatch_story(); }
            else
            {
                dispatch_campaign();
            }
        }
        return Result<bool>::success(true);
    }
    if (computer_actions())
    {
        const bool automatic = automatic_actions();
        const int previous_actor = battle_->moving_unit();
        bool done;
        if (npc_actions()) { done = battle_->tick_npc_actions(events.units, milliseconds); }
        else if (automatic) { done = battle_->tick_automatic_actions(events.units, milliseconds); }
        else
        {
            done = battle_->tick_hostile_actions(events.units, milliseconds);
        }

        if (prestrike_presentation_ || phase_ == Phase::campaign_blocked) { return Result<bool>::success(true); }
        const int actor = battle_->moving_unit() >= 0 ? battle_->moving_unit() : previous_actor;
        if (actor >= 0 && !battle_->ai_skill_pending())
        {
            auto poses = battle_->render_units(events.units);
            const auto& pose = poses.at(size_t(actor));
            map_.movement_camera(pose.x, pose.y);
        }
        if (teleport_)
        {
            return Result<bool>::success(true);
        }
        if (dispatch_campaign())
        {
            return Result<bool>::success(true);
        }
        if (done)
        {
            if (automatic)
            {
                phase_ = Phase::battle;
                end_battle_turn();
            }
            else if (npc_actions())
            {
                battle_->settle_teleport_pads(events.units, false);
                if (battle_->teleport_pending())
                {
                    return Result<bool>::success(true);
                }
                battle_->begin_hostile_side(events.units);
                phase_ = Phase::battle_intro;
                intro_elapsed_ = 0;
                banner_presentation_.reset();
            }
            else
            {
                // 438AA9 -> 46044D runs once for each army: clear the opposing reveal bit.
                if (events.army_modes)
                {
                    events.expire_army_reveal();
                    battle_->set_hostile_resources(events);
                }
                phase_ = Phase::battle_intro;
                intro_elapsed_ = 0;
                banner_presentation_.reset();
            }
        }
        return Result<bool>::success(true);
    }
    if (in_battle())
    {
        const bool was_moving = battle_->animating_movement();
        battle_->tick_movement(events.units, milliseconds);
        battle_->tick_combat_feedback(events.units, milliseconds);
        if (dispatch_campaign())
        {
            return Result<bool>::success(true);
        }
        if (battle_->state() == Battle::State::idle && std::none_of(events.units.begin(), events.units.end(), [&](const auto& unit)
                {
                    // 2D状态1仍是未结束行动；重载丢失菜单选择不能替它提交结束。
                    return unit.controllable() && unit.present(battle_->turn()) && !(unit.status_flags & 0x20) && (unit.status_flags & 0x80) && (unit.action_state == 0 || unit.action_state == 1);
                }))
        {
            end_battle_turn();
        }
        if (was_moving)
        {
            auto poses = battle_->render_units(events.units);
            int actor = battle_->moving_actor();
            if (actor < 0) { actor = battle_->selected(); }
            if (actor >= 0 && size_t(actor) < poses.size())
            {
                const auto& pose = poses[size_t(actor)];
                map_.movement_camera(pose.x, pose.y);
            }
        }
    }
    if (!battle_intro())
    {
        return Result<bool>::success(true);
    }
    if (presentation_driven_)
    {
        if (!banner_presentation_.tick(milliseconds))
        {
            return Result<bool>::success(true);
        }
    }
    else
    {
        // Headless simulations retain their explicit logical clock.
        intro_elapsed_ += std::min(milliseconds, banner_pose_duration_);
        if (intro_elapsed_ < banner_duration_)
        {
            return Result<bool>::success(true);
        }
    }
    if (!battle_->hostile_side() && dispatch_campaign())
    {
        return Result<bool>::success(true);
    }
    // 40D7D4: side 0 -> first-turn objectives -> player; side 1 -> AI;
    // increment the round only after AI, then show the next side-0 banner.
    if (battle_->hostile_side())
    {
        sync_movement_contexts();
        battle_->set_hostile_resources(events);
        battle_->begin_hostile_actions(events.units);
        phase_ = Phase::hostile_actions;
        intro_elapsed_ = 0;
    }
    else if (first_banner_)
    {
        first_banner_ = false;
        phase_ = Phase::objectives;
    }
    else
    {
        if (auto request = Campaign::save_request(Campaign::SavePoint::before_battle, 0, battle_->turn()))
        {
            autosave_requests_.push_back(*request);
        }
        phase_ = Phase::battle;
        select_ordered_player(true);
    }
    return Result<bool>::success(true);
}

auto Prologue::selection() const -> int { return selection_; }

auto Prologue::choice_confirmation_pending() const -> bool { return choice_confirmation_.has_value(); }

auto Prologue::cancel_choice_confirmation() -> void { choice_confirmation_.reset(); }

auto Prologue::move(int delta) -> void
{
    if (dialogue_scrolling() || (in_battle() && battle_->animating_movement()))
    {
        return;
    }
    if (choosing())
    {
        if (choice_confirmation_)
        {
            choice_confirmation_->toggle();
            return;
        }
        selection_ = std::clamp(selection_ + delta, 0, int(events.line_count(event_)) - 2);
    }
    else if (in_battle())
    {
        map_.pan(0, delta * 48);
    }
}

auto Prologue::pan(int dx, int dy) -> void
{
    if (choice_confirmation_)
    {
        if (dx || dy) { choice_confirmation_->toggle(); }
        return;
    }
    if (in_battle() && !battle_->animating_movement())
    {
        map_.pan(dx, dy);
    }
}

auto Prologue::edge_scroll(float x, float y) -> void
{
    if (x < -ui_offset_x() || x >= screen_width - ui_offset_x() || y < -ui_offset_y() || y >= screen_height - ui_offset_y()) { return; }
    if (in_battle() && !battle_->animating_movement() && (battle_->state() == Battle::State::idle || battle_->state() == Battle::State::movement || battle_->state() == Battle::State::attack_target))
    {
        int dx = 0, dy = 0;
        if (x < 10 - ui_offset_x()) { dx = -32; }
        else if (x > screen_width - ui_offset_x() - 10) { dx = 32; }
        if (y < 10 - ui_offset_y()) { dy = -32; }
        else if (y > screen_height - ui_offset_y() - 10) { dy = 32; }
        if (!dx && !dy) { return; }
        map_.pan(dx, dy);
        mouse(x, y, false);
    }
}

auto Prologue::set_auto_selection(bool enabled) -> void
{
    if (battle_)
    {
        battle_->set_auto_selection(enabled);
    }
}

auto Prologue::select_ordered_player(bool restart) -> void
{
    sync_movement_contexts();
    unsigned context = 0;
    if (events.army_modes)
    {
        context = unsigned((*events.army_modes)[0]);
    }
    if (battle_->select_next_player_unit(events.units, restart, context))
    {
        const auto& unit = events.units.at(size_t(battle_->selected()));
        map_.center(unit.x, unit.y);
    }
}

auto Prologue::set_mask_surfaces(bool enabled) -> void
{
    if (battle_)
    {
        battle_->set_mask_surfaces(enabled);
    }
}

auto Prologue::set_checker_mask(bool enabled) -> void { map_.set_checker_mask(enabled); }

auto Prologue::set_battle_menu_overlay(bool enabled) -> void { battle_menu_overlay_ = enabled; }

auto Prologue::sync_movement_contexts() -> void
{
    events.rebuild_army_modes();
    battle_->set_hostile_resources(events);
    battle_->set_movement_contexts(movement_contexts(events, map_));
}

auto Prologue::movement_contexts(const Events& events, const Map& map) -> std::vector<Battle::MovementContext>
{
    std::vector<Battle::MovementContext> contexts(events.units.size());
    for (size_t i = 0; i < contexts.size(); ++i)
    {
        contexts[i].status34 = events.units[i].status34;
        contexts[i].status118 = uint8_t(events.units[i].abilities >> 24);
        contexts[i].status116 = uint8_t(events.units[i].abilities >> 8);
        contexts[i].has_usable_ability = events.has_learned_ability(events.units[i]);
        contexts[i].movement_class = events.movement_class(events.units[i]);
        contexts[i].sprite_height = map.unit_height(events.units[i].appearance, events.units[i].direction, events.units[i].animation_action);
    }
    return contexts;
}

auto Prologue::mouse(float x, float y, bool click) -> void
{
    if (imported_preview_) { return; }
    if (campaign_travel_active()) { return; }
    if (interbattle_active())
    {
        interbattle_->mouse(int(x), int(y), click);
        if (interbattle_adapter_)
        {
            interbattle_->dispatch(interbattle_adapter_);
        }
        return;
    }
    if (campaign_modal())
    {
        if (click)
        {
            advance();
        }
        return;
    }
    if (dialogue_scrolling())
    {
        return;
    }
    if (in_battle())
    {
        if (finish_confirmation_)
        {
            if (battle_->selected() < 0 || size_t(battle_->selected()) >= events.units.size())
            {
                finish_confirmation_.reset();
                finish_direction_.reset();
                cancel_battle_selection();
                return;
            }
            finish_confirmation_->mouse(x, y, click);
            if (finish_confirmation_->result())
            {
                resolve_finish();
                return;
            }
            const auto& unit = events.units.at(size_t(battle_->selected()));
            auto [sx, sy] = map_.screen_position(unit.x, unit.y);
            int left = sx - 12, top = sy - 12;
            if (click && x >= left - 4 && x <= left + 96 && y >= top - 4 && y <= top + 60)
            {
                if (x <= left + 48 && y <= top + 28)
                {
                    finish_facing(3);
                }
                else if (y <= top + 28)
                {
                    finish_facing(2);
                }
                else if (x <= left + 44)
                {
                    finish_facing(0);
                }
                else if (x <= left + 92)
                {
                    finish_facing(1);
                }
            }
            finish_confirmation_->mouse(x, y, click);
            resolve_finish();
            return;
        }
        sync_movement_contexts();
        if ((battle_->state() == Battle::State::command || battle_->state() == Battle::State::attack_menu || battle_->state() == Battle::State::item_menu || battle_->state() == Battle::State::finish_confirm)
            && (battle_->selected() < 0 || size_t(battle_->selected()) >= events.units.size()))
        {
            cancel_battle_selection();
            return;
        }
        auto before = battle_->state();
        const int previous_selection = battle_->selected();
        unsigned context = 0;
        if (events.army_modes)
        {
            context = unsigned((*events.army_modes)[0]);
        }
        if (x < -ui_offset_x() || x >= screen_width - ui_offset_x() || y < -ui_offset_y() || y >= screen_height - ui_offset_y()) { return; }
        const auto clicked_cell = battle_->pick_surface(x, y, map_.camera_x, map_.camera_y);
        const bool empty_click = click && battle_->occupant(events.units, clicked_cell) < 0;
        battle_->mouse(events.units, x, y, click, map_.camera_x, map_.camera_y, context);
        if (!in_battle()) { return; }
        if (empty_click && battle_->state() == Battle::State::command && battle_->selected() >= 0 && battle_->selected() != previous_selection)
        {
            const auto& selected = events.units.at(size_t(battle_->selected()));
            map_.center(selected.x, selected.y);
        }
        begin_finish_confirmation();
        if (!battle_->animating_movement() && battle_->state() == Battle::State::command && before != Battle::State::command && battle_->selected() >= 0)
        {
            const auto& unit = events.units.at(battle_->selected());
            map_.movement_camera(unit.x, unit.y);
        }
        return;
    }
    if (choosing() && choice_confirmation_)
    {
        choice_confirmation_->mouse(x, y, click);
        if (choice_confirmation_->result()) { advance(); }
        return;
    }
    if (choosing() && x >= 149 && y >= 209 && y < 209 + (int(events.line_count(event_)) - 1) * 26)
    {
        int row = int(y - 209) / 26;
        if (row != selection_)
        {
            selection_ = row;
        }
        else if (click)
        {
            advance();
        }
    }
}

auto Prologue::begin_finish_confirmation() -> void
{
    if (!in_battle() || battle_->state() != Battle::State::finish_confirm || finish_confirmation_ || battle_->selected() < 0 || size_t(battle_->selected()) >= events.units.size())
    {
        return;
    }
    const auto& unit = events.units.at(size_t(battle_->selected()));
    auto [sx, sy] = map_.screen_position(unit.x, unit.y);
    size_t panel = sprite_offset(2, 197 - 142);
    int panel_height = int(word(cel_, panel + 2)), left = 320 - int(word(cel_, panel)) / 2, top = sy + 50;
    if (top + panel_height >= 479)
    {
        top = sy - (int(map_.unit_height(unit.appearance, unit.direction, unit.animation_action)) - 1) - panel_height + 32;
        auto movement_class = events.movement_class(unit);
        if (movement_class == 3 || movement_class == 4 || movement_class == 5)
        {
            top -= 64;
        }
        top = std::max(0, top);
    }
    // 45369A saves direction BEFORE 454159; cancel restores that baseline.
    finish_direction_ = unit.direction;
    battle_->orient_finish_threat(events, events.units);
    finish_confirmation_.emplace(root_, Menu(root_), 6, left, top, true);
}

auto Prologue::resolve_finish() -> void
{
    if (finish_confirmation_ && finish_confirmation_->result())
    {
        bool confirmed = *finish_confirmation_->result();
        if (!confirmed && finish_direction_ && battle_->selected() >= 0)
        {
            events.units.at(size_t(battle_->selected())).direction = *finish_direction_;
        }
        battle_->finish_action(events.units, confirmed);
        finish_confirmation_.reset();
        finish_direction_.reset();
        if (confirmed)
        {
            select_ordered_player(false);
        }
    }
}

auto Prologue::finish_facing(unsigned direction) -> void
{
    if (in_battle() && finish_confirmation_ && battle_->selected() >= 0)
    {
        auto& unit = events.units.at(size_t(battle_->selected()));
        if (!finish_direction_)
        {
            finish_direction_ = unit.direction;
        }
        if (unit.direction != (direction & 3))
        {
            unit.direction = direction & 3;
            unit.movement_frame = 0;
        }
    }
}

auto Prologue::cancel_battle_selection() -> void
{
    if (damage_area_baseline_ || teleport_ || script_hp_death_ || skill94_death_commit_ || synchronous_death_active())
    {
        return;
    }
    if (in_battle())
    {
        if (finish_confirmation_)
        {
            finish_confirmation_->cancel();
            resolve_finish();
        }
        else
        {
            battle_->cancel(events.units);
        }
    }
}

auto Prologue::battle_confirm() -> void
{
    if (in_battle())
    {
        if (finish_confirmation_)
        {
            finish_confirmation_->confirm();
            resolve_finish();
        }
        else
        {
            sync_movement_contexts();
            battle_->activate(events.units);
            if (in_battle()) { begin_finish_confirmation(); }
        }
    }
}

auto Prologue::battle_cycle(int delta) -> void
{
    if (in_battle() && !battle_->animating_movement())
    {
        if (finish_confirmation_)
        {
            finish_confirmation_->toggle();
        }
        else
        {
            battle_->cycle_command(delta);
        }
    }
}

auto Prologue::battle_cycle_target() -> void
{
    if (in_battle())
    {
        battle_->cycle_target(events.units);
    }
}

auto Prologue::battle_state() const -> Battle::State { return battle_ ? battle_->state() : Battle::State::idle; }

auto Prologue::camera() const -> std::pair<int, int> { return { map_.camera_x, map_.camera_y }; }

auto Prologue::restore_battle(Events restored, unsigned turn, bool resume_story, bool interbattle, bool prebattle) -> void
{
    scripted_action_event_.reset();
    rollback_synchronous_death();
    script_hp_death_.reset();
    script_hp_baseline_.reset();
    script_hp_map_baseline_.reset();
    script_hp_battle_baseline_.reset();
    suspended_deaths_.clear();
    starting_nested_death_ = false;
    skill94_death_commit_ = {};
    script_visual_event_.reset();
    skill88_visual_.reset();
    skill32_background_.clear();
    visual_slices_.clear();
    travel_map_.reset();
    deployment_requested_ = false;
    deployment_completed_ = false;
    // 原4367CB／4293AF在载入、场景重建前停曲；不将普通模态关闭当场景重建。
    if (music_audio_)
    {
        auto stopped = music_audio_(0);
        if (!stopped) { report_error(stopped.error()); }
    }
    ++music_restore_generation_;
    summon_map_.reset();
    summon_roster_.clear();
    summon_publish_ = {};
    rollback_synchronous_death();
    role_removal_pending_ = false;
    story_movement_.reset();
    story_group_.reset();
    story_group_units_.clear();
    story_hidden_units_.clear();
    campaign_choice_ = false;
    story_route_ = 0;
    arrivals_turn_ = 0;
    script_queue_.clear();
    prestrike_presentation_.reset();
    campaign_decision_.reset();
    campaign_settled_ = false;
    s1_side_discovered_ = false;
    s1_side_prompt_.reset();
    campaign_blocker_.clear();
    interbattle_.reset();
    events = std::move(restored);
    battle_.emplace(Battle::load(root_, events.map_id, disc_));
    battle_->enable_movement_animation();
    if (presentation_driven_) { battle_->enable_movement_presentation(); }
    battle_->restore_turn(turn);
    connect_combat_progression();
    // Flag changes reload the old map; do not give it the new map's chains.
    map_.set_dynamic_object_chains({});
    sync_event_flags();
    map_.set_dynamic_object_chains(events.dynamic_object_chains);
    map_.load(events.map_id);
    for (unsigned y = 0; y < map_.height * 2; ++y)
    {
        for (unsigned x = 0; x < map_.width - (y & 1); ++x)
        {
            if (!map_.object_at(int(x), int(y)))
            {
                battle_->clear_runtime_object({ int(x), int(y) });
            }
        }
    }
    finish_confirmation_.reset();
    finish_direction_.reset();
    dialogue_camera_target_.reset();
    phase_ = Phase::battle;
    first_banner_ = false;
    battle_->set_auto_selection(true);
    select_ordered_player(true);
    finished = true;
    restored_story_pending_ = resume_story && story_stage();
    if (resume_story && !interbattle && !story_stage() && turn == 1)
    {
        bool opening_pending = prebattle;
        for (size_t i = 0; i < events.event_count(); ++i)
        {
            opening_pending |= events.turn_trigger(i, 1);
        }
        if (opening_pending)
        {
            restored_story_pending_ = false;
            phase_ = Phase::briefing;
            briefing_offset_ = 0;
            prepare_briefing();
        }
    }
    if (interbattle)
    {
        if (!campaign_) { campaign_.emplace(root_); }
        interbattle_.emplace(root_, disc_);
        interbattle_->configure_town(root_, events.stage);
        campaign_settled_ = true;
        restored_story_pending_ = false;
        phase_ = Phase::interbattle;
    }
}

auto Prologue::show_objectives() -> void
{
    if (in_battle())
    {
        phase_ = Phase::objectives;
    }
}

auto Prologue::drawing_original_mouse() const -> bool { return in_battle() && battle_->has_movement_mouse(); }

auto Prologue::battle_command_origin() const -> Battle::Point { return battle_->command_origin(events.units, map_.camera_x, map_.camera_y); }

auto Prologue::battle_cursor(bool opening) const -> std::optional<Battle::Point>
{
    if (battle_->state() == Battle::State::attack_target)
    {
        return battle_->attack_target_cursor(events.units, map_.camera_x, map_.camera_y);
    }
    if (battle_->state() == Battle::State::finish_confirm && finish_confirmation_)
    {
        const auto [x, y] = finish_confirmation_->cursor_position();
        return Battle::Point{ x, y };
    }
    return battle_->command_cursor(events.units, map_.camera_x, map_.camera_y, opening);
}

auto Prologue::start_auto_battle() -> void
{
    if (in_battle() && !growth_active() && !battle_->animating_movement() && !battle_->combat_feedback_active())
    {
        finish_confirmation_.reset();
        finish_direction_.reset();
        sync_movement_contexts();
        battle_->set_hostile_resources(events);
        battle_->begin_automatic_actions(events.units);
        phase_ = Phase::automatic_actions;
    }
}

auto Prologue::end_battle_turn() -> void
{
    if (in_battle() && !battle_->animating_movement() && !battle_->combat_feedback_active())
    {
        finish_confirmation_.reset();
        finish_direction_.reset();
        sync_movement_contexts();
        battle_->set_hostile_resources(events);
        // 437B4A: finish allied NPC actions before entering the enemy side.
        battle_->begin_npc_actions(events.units);
        phase_ = Phase::npc_actions;
    }
}

auto Prologue::hostile_banner() const -> bool { return battle_intro() && battle_->hostile_side(); }

auto Prologue::battle_status() const -> std::string { return battle_ ? battle_->message() : std::string{}; }

auto Prologue::battle_selected() const -> int { return battle_ ? battle_->selected() : -1; }

auto Prologue::battle_command_index() const -> int { return battle_ ? battle_->command_index() : -1; }

auto Prologue::battle_requested_command() const -> int { return battle_ ? battle_->requested_command() : -1; }

auto Prologue::clear_battle_requested_command() -> void
{
    if (battle_)
    {
        battle_->clear_requested_command();
    }
}

auto Prologue::item_marker(int x, int y) const -> unsigned { return map_.dynamic_marker(x, y); }

auto Prologue::secret_item_at(int x, int y) const -> bool
{
    const unsigned chain = item_marker(x, y) & 255;
    return chain && chain <= events.dynamic_object_chains.size()
        && std::any_of(events.dynamic_object_chains[chain - 1].begin(), events.dynamic_object_chains[chain - 1].end(), [](unsigned item)
            {
                return item != 0;
            });
}

auto Prologue::item_cells() const -> std::vector<Battle::Point>
{
    if (!events.s1_rules) { return battle_->object_cells(12); }
    std::vector<Battle::Point> cells;
    for (int y = 0; y < int(map_.height * 2); ++y)
    {
        for (int x = 0; x < int(map_.width) - (y & 1); ++x)
        {
            if (secret_item_at(x, y)) { cells.push_back({ x, y }); }
        }
    }
    return cells;
}

auto Prologue::draw_secret_markers(std::vector<uint8_t>& image) const -> void
{
    if (!Settings::highlight_secrets || !battle_) { return; }
    for (unsigned y = 0; y < map_.height * 2; ++y)
    {
        for (unsigned x = 0; x < map_.width - (y & 1); ++x)
        {
            const bool item = secret_item_at(int(x), int(y));
            const unsigned category = battle_->object_category({ int(x), int(y) });
            const bool entrance = category == 6 || category == 11;
            if (!item && !entrance) { continue; }
            const auto point = map_.screen_position(int(x), int(y));
            for (int dx = -30; dx <= 30; ++dx)
            {
                const int dy = 15 - std::abs(dx) / 2;
                for (int sign : { -1, 1 })
                {
                    for (int thickness = -1; thickness <= 1; ++thickness)
                    {
                        const int px = point.first + 32 + dx, py = point.second + 16 + sign * dy + thickness;
                        if (px < 0 || px >= 640 || py < 0 || py >= 480) { continue; }
                        const size_t p = (size_t(py) * 640 + px) * 4;
                        image[p] = item ? 255 : 64;
                        image[p + 1] = 255;
                        image[p + 2] = item ? 0 : 255;
                        image[p + 3] = 255;
                    }
                }
            }
        }
    }
}

auto Prologue::draw_exchange_panel(const Menu& font, std::vector<uint8_t>& image, size_t actor, size_t target, UnitStatus::ExchangeValues values) -> Result<bool>
{
    if (synchronous_death_active() || campaign_modal()) { return Result<bool>::success(true); }
    if (actor >= events.units.size() || target >= events.units.size())
    {
        return Result<bool>::failure(make_error("Invalid exchange panel participants"));
    }
    auto left = events.units[actor], right = events.units[target];
    const auto& feedback = battle_->combat_feedback();
    if (feedback.active())
    {
        if (feedback.target == actor) { left.hp = feedback.hp_after; }
        if (feedback.target == target) { right.hp = feedback.hp_after; }
    }
    const auto position = map_.screen_position(right.x, right.y);
    if (position.second < 184) { status_panel_side_ = 2; }
    else if (position.second > 344) { status_panel_side_ = 1; }
    return unit_status_.try_draw_exchange(font, image, left, right, status_panel_side_ == 2 ? 363 : 0, values);
}

auto Prologue::pickup_at_unit(size_t index, std::vector<uint8_t>& inventory, uint8_t army_metadata) -> unsigned
{
    const unsigned item_count = word(caption_items_, 0);
    if (!battle_ || index >= events.units.size() || inventory.size() != item_count)
    {
        return 0;
    }
    const auto& u = events.units[index];
    if (!u.present(battle_->turn()) || !(u.status_flags & 0x80) || (u.status_flags & 0x20) || u.hostile() || (u.runtime_role_selector == 1 && !(army_metadata & 0x20)))
    {
        return 0;
    }
    unsigned marker = map_.dynamic_marker(u.x, u.y), chain = marker & 255;
    if (!chain || chain > events.dynamic_object_chains.size() || events.dynamic_object_chains.size() > 20)
    {
        return 0;
    }
    if (std::all_of(events.dynamic_object_chains[chain - 1].begin(), events.dynamic_object_chains[chain - 1].end(), [](unsigned id)
            {
                return !id;
            }))
    {
        return 0;
    }
    unsigned id = events.dynamic_object_chains[chain - 1][0];
    if (events.s1_rules)
    {
        if (id == 15 && u.id != 1) { return 0; }
    }
    else
    {
        battle_->mutate_random([&](auto& random, uint32_t seconds)
            {
                id = events.dynamic_object_chains[chain - 1][random.bounded(4, [seconds]
                    {
                        return seconds;
                    })];
                return true;
            });
    }
    if (!id || id > item_count || (!events.dr_rules && !events.s1_rules && (marker & 0x100) && !(u.abilities & 0x200000)))
    {
        return 0;
    }
    events.dynamic_object_chains[chain - 1].fill(0);
    if (inventory[id - 1] < 99)
    {
        ++inventory[id - 1];
    }
    if (map_.remove_dynamic_object(u.x, u.y) || !events.s1_rules)
    {
        battle_->clear_runtime_object({ u.x, u.y });
    }
    if (battle_->selected() == int(index))
    {
        battle_->commit_external_action();
    }
    return id;
}

auto Prologue::battle_turn() const -> unsigned { return battle_ ? battle_->turn() : 0; }

auto Prologue::screen_cell(Battle::Point p) const -> Battle::Point { return battle_->screen_center(p, map_.camera_x, map_.camera_y); }

auto Prologue::dialogue_layout() const -> std::optional<DialogueLayout>
{
    if ((phase_ != Phase::dialogue && phase_ != Phase::branch && phase_ != Phase::flag_dialogue && phase_ != Phase::campaign_dialogue) || dialogue_scrolling()) { return std::nullopt; }
    const auto line = events.line(event_, std::min(line_, size_t(events.line_count(event_) - 1)));
    auto speaker = std::find_if(events.units.begin(), events.units.end(), [&](const auto& unit)
        {
            return unit.id == unsigned(line.speaker);
        });
    if (speaker == events.units.end() || (speaker->status_flags & 0x20) || !(speaker->status_flags & 0x80)) { return std::nullopt; }
    // 地图外的剧情角色没有可绘制的箭头，沿用无地图定位的对话框。
    const auto position = map_.try_screen_position(speaker->x, speaker->y);
    if (!position) { return std::nullopt; }
    return DialogueLayout::locate(position.value().first, position.value().second, 226);
}

auto Prologue::line_index() const -> size_t { return line_; }

auto Prologue::page_index() const -> size_t { return page_; }

auto Prologue::dialogue_scrolling() const -> bool { return dialogue_camera_target_.has_value(); }

auto Prologue::advance() -> void
{
    auto result = try_advance();
    if (result)
    {
        return;
    }
    rollback_teleport();
    rollback_synchronous_death();
    report_error(result.error());
    campaign_blocker_ = result.error().message;
    if (phase_ != Phase::battle)
    {
        phase_ = Phase::campaign_blocked;
    }
}

auto Prologue::continue_victory_media() -> Result<bool>
{
    if (!settled_next_stage_) { return Result<bool>::failure(make_error("Victory media continuation unavailable")); }
    const auto media = events.victory_media.value_or(std::array<uint16_t, 4>{});
    if (victory_media_cursor_ == 0)
    {
        if (media[0])
        {
            auto movie = Flic::try_from_disc(root_, media[0], disc_);
            if (!movie) { return Result<bool>::failure(movie.error()); }
            temporary_movie_ = std::move(movie).value();
            auto frame = temporary_movie_->try_next(temporary_movie_frame_);
            if (!frame || !frame.value())
            {
                temporary_movie_.reset();
                return Result<bool>::failure(make_error("Victory movie first frame unavailable"));
            }
            temporary_movie_elapsed_ = 0;
            ++victory_media_cursor_;
            return Result<bool>::success(true);
        }
        ++victory_media_cursor_;
    }
    if (victory_media_cursor_ == 1)
    {
        if (media[1] && media[2] && media[3])
        {
            auto begun = begin_temporary_text(media[1], media[2], media[3], events.event_count());
            if (begun && begun.value()) { ++victory_media_cursor_; }
            return begun;
        }
        ++victory_media_cursor_;
    }
    const unsigned next = *settled_next_stage_;
    if (!next)
    {
        ending_.emplace(root_, events, disc_);
        phase_ = Phase::campaign_blocked;
    }
    else if (campaign().stage(next).mode == 3)
    {
        story_route_ = next;
        phase_ = Phase::story_ready;
    }
    else
    {
        interbattle_.emplace(root_, disc_);
        interbattle_->configure_town(root_, events.stage);
        if (events.stage >= 201 && events.interbattle_town_id) { interbattle_->configure_town(root_, events.interbattle_town_id); }
        phase_ = Phase::interbattle;
    }
    settled_next_stage_.reset();
    campaign_blocker_.clear();
    return Result<bool>::success(true);
}

auto Prologue::try_advance() -> Result<bool>
{
    if (travel_map_ && !travel_map_->travel_done()) { return Result<bool>::success(true); }
    if (growth_active()) { return Result<bool>::success(true); }
    if (temporary_text_ || temporary_movie_) { return Result<bool>::success(true); }
    if (deployment_requested_) { return Result<bool>::success(true); }
    if (teleport_ || evacuation_.active() || death_location_)
    {
        return Result<bool>::success(true);
    }
    if (ending_)
    {
        ending_->advance();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::campaign_rewards)
    {
        if (campaign_settled_)
        {
            return Result<bool>::success(true);
        }
        auto stage = campaign().stage(events.stage);
        size_t count = 0;
        while (count < events.units.size() && events.units[count].behavior != 2 && events.units[count].behavior != 3 && events.units[count].behavior != 8)
        {
            ++count;
        }
        auto settlement = Campaign::plan(stage, *campaign_decision_, std::span<const Events::Unit>(events.units.data(), count));
        const bool preview_end = events.s1_preview_last_stage == events.stage && events.s1_preview_last_stage != 0;
        settlement.next = campaign_->selected_route(events);
        auto staged = events;
        bool terminal = settlement.next == 0;
        bool next_story = !terminal && (events.s1_rules || campaign_->stage(settlement.next).mode == 3);
        std::optional<Interbattle> staged_hub;
        if (!terminal && !next_story)
        {
            staged_hub.emplace(root_, disc_);
            staged_hub->configure_town(root_, events.stage);
        }
        if (!campaign_reward_adapter_ || !campaign_reward_adapter_(staged, settlement))
        {
            return Result<bool>::failure(make_error("Original reward inventory/role baseline unavailable; settlement was not committed"));
        }
        events = std::move(staged);
        campaign_settled_ = true;
        if (preview_end) { return Result<bool>::success(true); }
        if (events.s1_rules && events.stage == 35)
        {
            auto interlude = Ending::create(root_, events, disc_);
            if (!interlude) { return Result<bool>::failure(interlude.error()); }
            ending_.emplace(std::move(*interlude.value()));
            phase_ = Phase::campaign_blocked;
            return Result<bool>::success(true);
        }
        if (events.s1_rules && s1_side_discovered_ && stage.side)
        {
            s1_side_prompt_.emplace(root_, std::vector<uint8_t>{ 0xb6, 0x69, 0xa4, 0x4a, 0xac, 0x7d, 0xb8, 0x5d }, 216, 160);
            return Result<bool>::success(true);
        }
        if (events.victory_media)
        {
            settled_next_stage_ = settlement.next;
            victory_media_cursor_ = 0;
            return continue_victory_media();
        }
        if (terminal)
        {
            // 40DDCF: successful battle with4F7CE0==0 returns state17h;
            // 40D6D6 dispatches41E9CF, not the next-battle hub.
            ending_.emplace(root_, events, disc_);
            campaign_blocker_.clear();
            phase_ = Phase::campaign_blocked;
            return Result<bool>::success(true);
        }
        if (next_story)
        {
            // 原410478的4104B9–4104D8：下一关mode3直接41610D，不进入经营。
            story_route_ = settlement.next;
            phase_ = Phase::story_ready;
            campaign_blocker_.clear();
            return Result<bool>::success(true);
        }
        interbattle_ = std::move(staged_hub);
        if (events.stage >= 201 && interbattle_ && events.interbattle_town_id)
        {
            interbattle_->configure_town(root_, events.interbattle_town_id);
        }
        phase_ = Phase::interbattle;
        campaign_blocker_.clear();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::campaign_defeat || phase_ == Phase::campaign_blocked || phase_ == Phase::story_ready || interbattle_active())
    {
        return Result<bool>::success(true);
    }
    if (script_hp_death_ || skill94_death_commit_ || in_battle() || computer_actions() || battle_intro() || phase_ == Phase::story_animation || phase_ == Phase::story_movement || phase_ == Phase::story_disappearance || phase_ == Phase::story_wait || dialogue_scrolling())
    {
        return Result<bool>::success(true);
    }
    if (showing_objectives())
    {
        dialogue_camera_target_.reset();
        phase_ = Phase::battle;
        finished = true;
        select_ordered_player(true);
        return Result<bool>::success(true);
    }
    if (choosing())
    {
        if (!choice_confirmation_)
        {
            choice_confirmation_.emplace(root_, Menu(root_), 6, 149, 232 + selection_ * 26, true);
            return Result<bool>::success(true);
        }
        if (!choice_confirmation_->result()) { choice_confirmation_->confirm(); }
        const bool accepted = *choice_confirmation_->result();
        choice_confirmation_.reset();
        if (!accepted) { return Result<bool>::success(true); }
        chosen_ = unsigned(selection_ + 1);
        if (events.stage == 140 && chosen_ == 3 && events.fantasy_stage)
        {
            events.clear_stage_flags();
            events.load_stage(events.fantasy_stage);
            if (auto request = Campaign::save_request(Campaign::SavePoint::before_stage_story, 0, 1))
            {
                autosave_requests_.push_back(*request);
            }
            map_.set_dynamic_object_chains(events.dynamic_object_chains);
            sync_event_flags();
            map_.load(events.map_id);
            map_.center(events.units.front().x, events.units.front().y);
            phase_ = Phase::briefing;
            briefing_offset_ = 0;
            prepare_briefing();
            return Result<bool>::success(true);
        }
        if (synchronous_death_active())
        {
            auto chosen = synchronous_death_stack_->finish_choice(events, chosen_);
            if (!chosen)
            {
                rollback_synchronous_death();
                return chosen;
            }
            continue_synchronous_death();
            return Result<bool>::success(true);
        }
        events.choose(event_, chosen_);
        if (story_stage())
        {
            dispatch_story();
            return Result<bool>::success(true);
        }
        if (campaign_choice_)
        {
            campaign_choice_ = false;
            phase_ = campaign_choice_return_;
            for (size_t i = 0; i < events.event_count(); ++i)
            {
                if (events.branch_trigger(i))
                {
                    events.consume_branch(i);
                    script_queue_.push_back(i);
                }
            }
            if (!script_queue_.empty())
            {
                start_campaign_script();
            }
            else
            {
                dispatch_campaign();
            }
            return Result<bool>::success(true);
        }
        for (size_t i = 0; i < events.event_count(); ++i)
        {
            if (events.branch_trigger(i))
            {
                event_ = i;
                events.consume_branch(i);
                line_ = 0;
                phase_ = Phase::branch;
                prepare();
                return Result<bool>::success(true);
            }
        }
        if (chosen_ == 3 && events.fantasy_stage)
        {
            phase_ = Phase::flag_dialogue;
            return Result<bool>::success(true);
        }
        return Result<bool>::failure(make_error("Missing original choice branch"));
    }
    if (phase_ == Phase::briefing)
    {
        if (travel_map_ && briefing_visible_ < briefing_page_.size())
        {
            briefing_visible_ = briefing_page_.size();
            briefing_elapsed_ = 0;
            briefing_presented_ = false;
            return Result<bool>::success(true);
        }
        if (briefing_offset_ < events.briefing.size())
        {
            prepare_briefing();
            return Result<bool>::success(true);
        }
        travel_map_.reset();
        phase_ = Phase::dialogue;
        event_ = 0;
        while (event_ < events.event_count() && !events.turn_trigger(event_, 1))
        {
            ++event_;
        }
        line_ = 0;
        if (event_ == events.event_count())
        {
            if (story_stage())
            {
                dispatch_story();
            }
            else
            {
                enter_stage_battle();
            }
        }
        else if (!events.line_count(event_))
        {
            events.complete(event_);
            if (story_stage())
            {
                dispatch_story();
            }
            else
            {
                enter_stage_battle();
            }
        }
        else
        {
            prepare();
        }
        return Result<bool>::success(true);
    }
    if (text_revealing())
    {
        revealed_glyphs_ = pages_.at(page_).size();
        return Result<bool>::success(true);
    }
    if (page_ + 1 < pages_.size())
    {
        if (script_effect_audio_)
        {
            auto played = script_effect_audio_(100, 0);
            if (!played) { return Result<bool>::failure(played.error()); }
        }
        ++page_;
        revealed_glyphs_ = 0;
        text_elapsed_ = 0;
        return Result<bool>::success(true);
    }
    if (music_audio_ && dialogue_music_after_ > 0)
    {
        auto played = music_audio_(unsigned(dialogue_music_after_));
        if (!played) { return played; }
    }
    if (script_effect_audio_)
    {
        auto played = script_effect_audio_(100, 0);
        if (!played) { return Result<bool>::failure(played.error()); }
    }
    if (++line_ < events.line_count(event_))
    {
        prepare();
        return Result<bool>::success(true);
    }
    if (synchronous_death_active())
    {
        continue_synchronous_death();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::campaign_dialogue && events.type(event_) == 9 && events.condition(event_) == 6)
    {
        events.script_route = events.event_word(event_, 5);
    }
    events.complete(event_);
    if (script_hp_baseline_) { commit_scripted_hp_death(); }
    if (scripted_battle_return_ && phase_ == Phase::flag_dialogue)
    {
        dispatch_story();
        return Result<bool>::success(true);
    }
    if (story_stage() && (phase_ == Phase::dialogue || phase_ == Phase::branch || phase_ == Phase::flag_dialogue))
    {
        if (phase_ == Phase::flag_dialogue && events.condition(event_) == 6)
        {
            story_route_ = unsigned(events.event_word(event_, 5));
            phase_ = Phase::story_ready;
        }
        else
        {
            dispatch_story();
        }
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::campaign_dialogue)
    {
        phase_ = script_return_;
        if (prestrike_presentation_)
        {
            restore_prestrike_presentation();
            const bool resumed = battle_->resume_deferred_strike(events.units);
            if (!resumed) { return Result<bool>::failure(make_error("S1 suspended strike could not resume")); }
            return Result<bool>::success(true);
        }
        if (!script_queue_.empty())
        {
            auto resume = script_return_;
            start_campaign_script();
            script_return_ = resume;
        }
        else if (phase_ == Phase::campaign_rewards)
        {
            dispatch_campaign();
        }
        else
        {
            dispatch_campaign();
        }
        return Result<bool>::success(true);
    }
    if (events.stage != 140)
    {
        enter_stage_battle();
        return Result<bool>::success(true);
    }
    if (phase_ == Phase::dialogue)
    {
        for (size_t i = 0; i < events.event_count(); ++i)
        {
            if (events.flag_trigger(i) && events.condition(i) == 0)
            {
                event_ = i;
                line_ = 0;
                phase_ = Phase::choice;
                selection_ = 0;
                prepare();
                return Result<bool>::success(true);
            }
        }
    }
    else if (phase_ == Phase::branch)
    {
        if (events.stage == 140 && (chosen_ == 1 || chosen_ == 2))
        {
            unsigned route_dialogue = 0;
            for (size_t i = 0; i < events.event_count(); ++i)
            {
                if (events.type(i) == 9 && events.condition(i) == 0 && route_dialogue++ == chosen_ - 1)
                {
                    event_ = i;
                    line_ = 0;
                    phase_ = Phase::flag_dialogue;
                    prepare();
                    return Result<bool>::success(true);
                }
            }
            return Result<bool>::failure(make_error("Original stage 140 route dialogue is missing"));
        }
        for (size_t i = 0; i < events.event_count(); ++i)
        {
            if (events.flag_dialogue_trigger(i))
            {
                event_ = i;
                line_ = 0;
                phase_ = Phase::flag_dialogue;
                prepare();
                return Result<bool>::success(true);
            }
        }
    }
    else if (phase_ == Phase::flag_dialogue)
    {
        events.clear_stage_flags();
        unsigned next_stage = chosen_ == 1 ? events.first_stage : events.alternate_stage;
        if (chosen_ == 3)
        {
            if (!events.fantasy_stage) { return Result<bool>::failure(make_error("Fantasy route target is not configured")); }
            next_stage = events.fantasy_stage;
        }
        if (next_stage > 168 && next_stage < 201) { return Result<bool>::failure(make_error("Fantasy route target stage is not exported: " + std::to_string(next_stage))); }
        if (events.stage != next_stage)
        {
            events.load_stage(next_stage);
        }
        if (auto request = Campaign::save_request(Campaign::SavePoint::before_stage_story, 0, 1))
        {
            autosave_requests_.push_back(*request);
        }
        map_.set_dynamic_object_chains(events.dynamic_object_chains);
        sync_event_flags();
        map_.load(events.map_id);
        map_.center(events.units.front().x, events.units.front().y);
        phase_ = Phase::briefing;
        briefing_offset_ = 0;
        prepare_briefing();
        return Result<bool>::success(true);
    }
    report_error(make_error("Unsupported original prologue event transition stage=" + std::to_string(events.stage)
        + " phase=" + std::to_string(int(phase_)) + " event=" + std::to_string(event_)));
    phase_ = Phase::campaign_blocked;
    campaign_blocker_ = "Unsupported original prologue event transition";
    return Result<bool>::success(true);
}

auto Prologue::draw_status_terrain(const Menu& font, std::vector<uint8_t>& image, const Events::Unit& unit, int panel_y) const -> void
{
    map_.draw_terrain(font, image, unit.x, unit.y, panel_y);
    if (battle_->cell({ unit.x, unit.y }).ground == 1) { return; }
    const auto effect = battle_->terrain_effect(events, unit, { unit.x, unit.y });
    if (effect.result != 1) { return; }
    // 42C3C6：人物地形信息另绘攻防图标及有符号加成，空地预览不绘。
    sprite(image, sprite_offset(2, 190u - 142u), false, 527, panel_y + 91);
    sprite(image, sprite_offset(2, 191u - 142u), false, 577, panel_y + 91);
    for (unsigned i = 0; i < 2; ++i)
    {
        const int value = int(int8_t(effect.bytes[i + 1]));
        const std::string sign = value < 0 ? "-" : "+";
        const auto number = std::to_string(std::abs(value));
        font.draw_small(image, { sign.begin(), sign.end() }, i ? 599 : 548, panel_y + 92, 137, true);
        font.draw_small(image, { number.begin(), number.end() }, i ? 607 : 556, panel_y + 92, 137, true);
    }
}

auto Prologue::draw_terrain_panel(const Menu& font, std::vector<uint8_t>& image, int x, int y, int panel_y) const -> void
{
    std::vector<uint8_t> leftStrip(514u * 117 * 4);
    for (int row = 0; row < 117; ++row)
    {
        const size_t offset = size_t(panel_y + row) * 640 * 4;
        std::copy_n(image.begin() + offset, 514 * 4, leftStrip.begin() + size_t(row) * 514 * 4);
    }
    sprite(image, sprite_offset(2, 143 - 142), false, 0, panel_y);
    for (int row = 0; row < 117; ++row)
    {
        const size_t offset = size_t(panel_y + row) * 640 * 4;
        std::copy_n(leftStrip.begin() + size_t(row) * 514 * 4, 514 * 4, image.begin() + offset);
    }
    map_.draw_terrain(font, image, x, y, panel_y);
}

auto Prologue::draw_battle_edge_hud(const Menu& font, std::vector<uint8_t>& image) const -> void
{
    if (!in_battle() || battle_menu_overlay_ || battle_->animating_movement() || skill_visual_active() || battle_->combat_feedback_active() || temporary_text_active() || (battle_->state() != Battle::State::idle && battle_->state() != Battle::State::movement)) { return; }
    const int stride = framebuffer_width(image), height = framebuffer_height(image);
    if (stride != screen_width || height != screen_height) { fatal("Invalid battle HUD framebuffer"); }
    if (battle_->hovered_unit(events.units) < 0 && battle_->hovered_cell().x >= 0 && battle_->hovered_cell().y >= 0)
    {
        thread_local std::vector<uint8_t> panel(640u * 480 * 4);
        std::fill_n(panel.begin(), 640u * 117 * 4, uint8_t{ 0 });
        draw_terrain_panel(font, panel, battle_->hovered_cell().x, battle_->hovered_cell().y, 0);
        const int top = status_panel_side_ == 2 ? height - 117 : 0;
        for (int y = 0; y < 117; ++y)
        {
            std::copy_n(panel.begin() + (size_t(y) * 640 + 514) * 4, 126 * 4, image.begin() + (size_t(top + y) * stride + stride - 126) * 4);
        }
    }
    constexpr bool minimap_enabled = false;
    if (!minimap_enabled || battle_->selected() >= 0) { return; }
    constexpr int width = 160, mini_height = 120;
    if (battle_mini_.empty() || battle_mini_map_ != map_.map_id || battle_mini_chains_ != events.dynamic_object_chains)
    {
        auto snapshot = map_;
        battle_mini_ = snapshot.overview(width, mini_height);
        battle_mini_map_ = map_.map_id;
        battle_mini_chains_ = events.dynamic_object_chains;
    }
    for (int y = 0; y < mini_height; ++y) { std::copy_n(battle_mini_.begin() + size_t(y) * width * 4, width * 4, image.begin() + size_t(y) * stride * 4); }
    for (const auto& unit : events.units)
    {
        if (!unit.present(battle_->turn()) || !(unit.status_flags & 0x80) || (unit.status_flags & 0x20)) { continue; }
        const int x = std::clamp((unit.x * 64 + (unit.y & 1) * 32 + 32) * width / int(map_.width * 64), 1, width - 2);
        const int y = std::clamp((unit.y * 16 + 16) * mini_height / int(map_.height * 32), 1, mini_height - 2);
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                const size_t p = (size_t(y + dy) * stride + x + dx) * 4;
                image[p] = unit.hostile() || unit.npc_class() ? 255 : 0;
                image[p + 1] = unit.hostile() ? 0 : 255;
                image[p + 2] = 0;
                image[p + 3] = 255;
            }
        }
    }
}

auto Prologue::mask_ground_selection(std::vector<uint8_t>& pixels, Battle::Point cell) const -> void { map_.mask_selection(pixels, cell.x, cell.y); }

auto Prologue::draw(const Menu& font, const std::function<void(std::vector<uint8_t>&)>& groundOverlay, bool commandOverlay) const -> std::vector<uint8_t>
{
    if (texture_resources.active()) { texture_resources.set_elapsed(animation_elapsed_); }
    auto image = draw_uncycled(font, groundOverlay, commandOverlay);
    std::optional<size_t> departure;
    if (physical_departure_ && physical_departure_notice_ms_) { departure = *physical_departure_; }
    else if (skill94_death_commit_ && skill94_departure_ && skill94_departure_wait_ms_) { departure = skill94_departure_target_; }
    if (departure)
    {
        auto text = events.units.at(*departure).name;
        text.push_back(' ');
        const auto& notice = font.text_bytes(0x1BC / 4);
        text.insert(text.end(), notice.begin(), notice.end());
        font.draw_original_large(image, text, ui_offset_x() + 176, ui_offset_y() + 80, 255);
    }
    cycle_frame(image);
    return image;
}

auto Prologue::cycle_frame(std::vector<uint8_t>& image) const -> void
{
    if (palette_effects_ && phase_ != Phase::briefing && !interbattle_active() && !ending_active() && !temporary_text_active()) { palette_effects_->cycle(image, animation_elapsed_); }
}

auto Prologue::prepare_visual_background(const std::function<Result<std::vector<uint8_t>>(Map&)>& prepare, bool shake) -> Result<std::vector<uint8_t>>
{
    std::vector<VisualSlice> slices;
    for (int y = 0; y < screen_height; y += 480)
    {
        for (int x = 0; x < screen_width; x += 640)
        {
            VisualSlice slice{ map_ };
            slice.map.camera_x += x - ui_offset_x();
            slice.map.camera_y += y - ui_offset_y();
            if (shake)
            {
                slice.shake_source = slice.map.draw();
                slice.map.draw_units(slice.shake_source, events.units, battle_->turn());
                slice.shake_frame = slice.shake_source;
            }
            auto background = prepare(slice.map);
            if (!background) { return background; }
            slice.background = std::move(background).value();
            slices.push_back(std::move(slice));
        }
    }
    auto center = prepare(map_);
    if (!center) { return center; }
    visual_slices_ = std::move(slices);
    wide_shake_frame_.clear();
    wide_shake_cursor_ = -1;
    return center;
}

auto Prologue::wide_frame(const Menu& font, const std::vector<uint8_t>& center, bool cycle, const std::function<void(std::vector<uint8_t>&)>& groundOverlay) const -> std::vector<uint8_t>
{
    if (campaign_travel_active() || phase_ == Phase::briefing || interbattle_active() || ending_active() || temporary_text_ || temporary_movie_ || campaign_defeated())
    {
        std::vector<uint8_t> image(WideViewport::bytes());
        paste_page_center(image, center);
        return image;
    }
    // 侧片复用完整人物／地形遮挡顺序，快照隔离其展示时钟和世界缓冲。
    if (map_.invisibility_present_pending())
    {
        unsigned slice = 0;
        auto image = WideViewport::render([&](int, int)
            {
                auto pixels = map_.present_invisibility_viewport(slice++);
                if (cycle) { cycle_frame(pixels); }
                return pixels;
            });
        paste_page_center(image, center);
        return image;
    }
    auto visual_background = [&](const std::vector<uint8_t>& middle, bool shake)
    {
        size_t index = 0;
        auto image = WideViewport::render([&](int, int)
            {
                const auto& slice = visual_slices_.at(index++);
                return shake ? slice.shake_source : slice.background;
            });
        paste_page_center(image, middle);
        return image;
    };
    if (skill88_visual_ && !visual_slices_.empty())
    {
        const auto frame = skill88_visual_->frame();
        if (spell_dispatch_ == 7 && frame < 7)
        {
            const auto source = visual_background(spell_shake_source_, true);
            if (wide_shake_frame_.empty()) { wide_shake_frame_ = source; }
            if (wide_shake_cursor_ != int(frame))
            {
                // 原震动是连续索引缓冲移动，不在切片接缝重新起行。
                if ((7 - frame) & 1) { std::copy_n(source.begin() + 8, source.size() - 8, wide_shake_frame_.begin()); }
                else
                {
                    std::copy_n(source.begin(), source.size() - 8, wide_shake_frame_.begin() + 8);
                }
                wide_shake_cursor_ = int(frame);
            }
            auto image = wide_shake_frame_;
            if (cycle) { cycle_frame(image); }
            return image;
        }
        if (spell_dispatch_ == 8 && frame >= spell_primary_frames_)
        {
            auto source = visual_background(skill32_background_, false);
            auto image = source;
            const int shift = ((frame - spell_primary_frames_) & 1) ? 2 : -2;
            for (int y = 0; y < screen_height; ++y)
            {
                const size_t row = size_t(y) * screen_width * 4;
                const size_t from = row + (shift > 0 ? 8 : 0), to = row + (shift < 0 ? 8 : 0);
                std::copy_n(source.begin() + from, (screen_width - 2) * 4, image.begin() + to);
            }
            if (cycle) { cycle_frame(image); }
            return image;
        }
    }
    size_t slice_index = 0;
    auto side = [&](int offset, int vertical)
    {
        if ((skill32_visual_ || skill88_visual_ || skill94_visual_) && !visual_slices_.empty())
        {
            const auto& slice = visual_slices_.at(slice_index++);
            auto image = draw_visual(slice.map, slice.background, slice.shake_source, slice.shake_frame, slice.shake_cursor);
            if (cycle) { cycle_frame(image); }
            return image;
        }
        auto saved = map_;
        struct Restore
        {
            Map& map;
            Map saved;
            ~Restore() { map = std::move(saved); }
        } restore{ map_, std::move(saved) };
        map_.camera_x += offset;
        map_.camera_y += vertical;
        auto image = draw_uncycled(font, groundOverlay, false, true);
        if (battle_intro())
        {
            palette_effects_->transform_rect(image, 0, 121 - vertical, 640, 1, 6);
            palette_effects_->transform_rect(image, 0, 122 - vertical, 640, 176, 5);
            palette_effects_->transform_rect(image, 0, 298 - vertical, 640, 1, 6);
        }
        if (cycle) { cycle_frame(image); }
        return image;
    };
    auto image = WideViewport::render(side);
    paste_page_center(image, center);
    if (battle_intro())
    {
        const auto pose = banner(presentation_driven_ ? banner_presentation_.pose() : intro_elapsed_ / banner_pose_duration_);
        if (pose.strip == 320)
        {
            const int top = 234 + ui_offset_y();
            const int height = int(word(cel_, sprite_offset(2, 152 - 142) + 2)) + 1;
            for (int y = top; y < std::min(screen_height, top + height); ++y)
            {
                const size_t row = size_t(y) * screen_width * 4;
                for (int x = 0; x < ui_offset_x(); ++x)
                {
                    std::copy_n(image.begin() + row + size_t(ui_offset_x()) * 4, 4, image.begin() + row + size_t(x) * 4);
                }
                for (int x = ui_offset_x() + 640; x < screen_width; ++x)
                {
                    std::copy_n(image.begin() + row + size_t(ui_offset_x() + 639) * 4, 4, image.begin() + row + size_t(x) * 4);
                }
            }
        }
    }
    return image;
}

auto Prologue::draw_visual(const Map& map_, const std::vector<uint8_t>& skill32_background_, const std::vector<uint8_t>& spell_shake_source_, std::vector<uint8_t>& spell_shake_frame_, int& spell_shake_cursor_) const -> std::vector<uint8_t>
{
    if (skill94_visual_)
    {
        return map_.skill32_frame(skill32_background_, skill94_visual_->current(), events.units, battle_->turn(), skill32_target_);
    }
    if (skill88_visual_)
    {
        auto anchor = events.units.at(skill32_target_);
        if (skill_area_center_)
        {
            anchor.x = skill_area_center_->x;
            anchor.y = skill_area_center_->y;
        }
        if (spell_followup_ && spell_dispatch_ == 0 && skill88_visual_->frame() >= spell_primary_frames_)
        {
            if (spell_transfer_visual_source_) { anchor = events.units.at(*spell_transfer_visual_source_); }
            return map_.skill88_frame(skill32_background_, *spell_followup_, anchor, skill88_visual_->frame() - spell_primary_frames_);
        }
        if (!spell_cells_.empty())
        {
            const size_t frame = skill88_visual_->frame();
            if (spell_followup_ && frame >= spell_primary_frames_)
            {
                return map_.skill88_frame(skill32_background_, *spell_followup_, anchor, frame - spell_primary_frames_);
            }
            auto image = skill32_background_;
            for (const auto& cell : spell_cells_)
            {
                if (frame < cell.start || frame - cell.start >= spell_primary_frames_) { continue; }
                image = map_.skill88_frame(image, *skill88_visual_, cell.anchor, frame - cell.start, &events.units, battle_->turn());
            }
            return image;
        }
        if (spell_dispatch_ == 7 && skill88_visual_->frame() < 7)
        {
            // 46C34D moves 0x4AFFE indexed bytes, crossing scanline boundaries.
            if (spell_shake_cursor_ != int(skill88_visual_->frame()))
            {
                spell_shake_frame_ = Skill88Visual::shake_frame(spell_shake_source_, spell_shake_frame_, 7 - unsigned(skill88_visual_->frame()));
                spell_shake_cursor_ = int(skill88_visual_->frame());
            }
            return spell_shake_frame_;
        }
        if (spell_dispatch_ == 8 && skill88_visual_->frame() >= spell_primary_frames_)
        {
            auto image = skill32_background_;
            const int shift = ((skill88_visual_->frame() - spell_primary_frames_) & 1) ? 2 : -2;
            for (int y = 0; y < 480; ++y)
            {
                for (int x = 0; x < 640; ++x)
                {
                    const int source = x + shift;
                    if (source < 0 || source >= 640) { continue; }
                    std::copy_n(skill32_background_.begin() + (y * 640 + source) * 4, 4, image.begin() + (y * 640 + x) * 4);
                }
            }
            return image;
        }
        if (!skill78_targets_.empty())
        {
            auto image = skill32_background_;
            for (size_t n = 0; n < skill78_targets_.size(); ++n)
            {
                const auto frame = skill88_visual_->frame();
                if (frame < n * 3 || frame - n * 3 >= skill78_frame_count_) { continue; }
                image = map_.skill88_frame(image, *skill88_visual_, events.units.at(skill78_targets_[n]), frame - n * 3, &events.units, battle_->turn());
            }
            return image;
        }
        if (spell_dispatch_ == 7) { return map_.skill88_frame(skill32_background_, *skill88_visual_, anchor, skill88_visual_->frame() - 7); }
        if (script_visual_event_ && skill88_visual_->anchor_x() != -1 && skill88_visual_->anchor_y() != -1)
        {
            return map_.skill88_frame(skill32_background_, *skill88_visual_, anchor, std::nullopt, &events.units, battle_->turn());
        }
        return map_.skill88_frame(skill32_background_, *skill88_visual_, anchor);
    }
    if (skill32_visual_)
    {
        return map_.skill32_frame(skill32_background_, skill32_visual_->current(), events.units, battle_->turn(), skill32_target_, &*skill32_visual_);
    }
    return {};
}

auto Prologue::draw_uncycled(const Menu& font, const std::function<void(std::vector<uint8_t>&)>& groundOverlay, bool commandOverlay, bool worldOnly, FullWidthCanvas* canvas) const -> std::vector<uint8_t>
{
    if (imported_preview_)
    {
        auto image = map_.draw();
        map_.draw_units(image, events.units, 1, animation_elapsed_);
        return image;
    }
    if (travel_map_ && !travel_map_->travel_done()) { return travel_map_->draw(font); }
    if (texture_resources.active()) { texture_resources.set_elapsed(animation_elapsed_); }
    if (!worldOnly && temporary_movie_) { return temporary_movie_frame_; }
    if (!worldOnly && temporary_text_) { return temporary_text_->draw(); }
    map_.set_army_modes(events.army_modes);
    if (death_location_)
    {
        auto image = map_.draw();
        map_.draw_units(image, damage_area_poses(), battle_->turn(), animation_elapsed_);
        auto result = map_.draw_completion_location(font, image, death_location_->first, death_location_->second);
        if (!result) { report_error(result.error()); }
        return image;
    }
    if (!worldOnly && map_.invisibility_present_pending()) { return map_.present_invisibility_viewport(); }
    if (!worldOnly && (skill32_visual_ || skill88_visual_ || skill94_visual_))
    {
        return draw_visual(map_, skill32_background_, spell_shake_source_, spell_shake_frame_, spell_shake_cursor_);
    }
    if (!worldOnly && ending_)
    {
        return ending_->draw();
    }
    if (!worldOnly && interbattle_active())
    {
        return interbattle_->draw();
    }
    auto image = map_.draw();
    auto story_units = damage_area_poses();
    for (size_t index : story_hidden_units_)
    {
        if (index < story_units.size())
        {
            story_units[index].status_flags &= ~0x80u;
        }
    }
    if (story_group_ && !story_group_->draw_completed())
    {
        const auto& tracks = story_group_->tracks();
        const size_t count = std::min(story_group_units_.size(), tracks.size());
        for (size_t i = 0; i < count; ++i)
        {
            const size_t unit = story_group_units_[i];
            if (!tracks[i].active() && unit < story_units.size())
            {
                story_units[unit].status_flags &= ~0x80u;
            }
        }
    }
    if (!worldOnly && phase_ == Phase::campaign_rewards && !growth_active())
    {
        campaign().render_rewards(image, campaign().stage(events.stage), events.units);
        if (s1_side_prompt_) { s1_side_prompt_->draw(image, font); }
        return image;
    }
    if (phase_ == Phase::story_animation || phase_ == Phase::story_movement || phase_ == Phase::story_disappearance || phase_ == Phase::story_wait)
    {
        map_.draw_units(image, story_units, battle_ && !story_stage() ? battle_->turn() : 1, animation_elapsed_);
        return image;
    }
    if (phase_ == Phase::campaign_defeat || phase_ == Phase::campaign_blocked || phase_ == Phase::story_ready)
    {
        if (!worldOnly && campaign_defeated() && defeat_frame_ < defeat_frames_.size())
        {
            const auto& frame = defeat_frames_[defeat_frame_];
            std::fill(image.begin(), image.end(), 0);
            for (size_t pixel = 3; pixel < image.size(); pixel += 4) { image[pixel] = 255; }
            for (unsigned y = 0; y < frame.height; ++y)
            {
                for (unsigned x = 0; x < frame.width; ++x)
                {
                    unsigned color = frame.pixels[y * frame.width + x];
                    size_t dst = (size_t(y) * 640 + x) * 4;
                    for (unsigned k = 0; k < 3; ++k) { image[dst + k] = uint8_t(unsigned(pal_.at(color * 3 + k)) * 255 / 63); }
                }
            }
        }
        return image;
    }
    if (battle_intro() || showing_objectives())
    {
        std::vector<Events::Unit> visible;
        for (const auto& unit : events.units)
        {
            if (unit.present(battle_->turn()))
            {
                visible.push_back(unit);
            }
        }
        map_.draw_units(image, visible, battle_->turn(), animation_elapsed_);
        if (worldOnly) { return image; }
        if (battle_intro())
        {
            // sub_438719: one 50% edge, 176 rows at 60%, then the other edge.
            // 中央与侧片各自处理一次，避免canvas回调重建时漏掉或重复压暗侧片。
            palette_effects_->transform_rect(image, 0, 121, 640, 1, 6);
            palette_effects_->transform_rect(image, 0, 122, 640, 176, 5);
            palette_effects_->transform_rect(image, 0, 298, 640, 1, 6);
            auto b = banner(presentation_driven_ ? banner_presentation_.pose() : intro_elapsed_ / banner_pose_duration_);
            sprite(image, sprite_offset(2, (battle_->hostile_side() ? 149 : 150) - 142), false, 208, b.y);
            font.draw_banner_ascii(image, { 'T', 'U', 'R', 'N' }, b.turn_x, 250);
            auto turn = std::to_string(battle_->turn());
            font.draw_banner_ascii(image, std::vector<uint8_t>(turn.begin(), turn.end()), b.number_x, 250);
            sprite(image, sprite_offset(2, 152 - 142), false, b.strip - 320, 234, true);
            sprite(image, sprite_offset(2, 153 - 142), false, 639 - b.strip, 234, true);
        }
        else
        {
            size_t panel = sprite_offset(2, 207 - 142);
            int left = 320 - int((word(cel_, panel) + 1) / 2), top = 240 - int((word(cel_, panel + 2) + 1) / 2);
            sprite(image, panel, false, left, top);
            auto heading = font.text_bytes(47);
            font.draw_original_large(image, heading, left + 320 - int(heading.size()) * 6, top + 17, 57);
            font.draw_original_large(image, font.text_bytes(48), left + 90, top + 57, 54);
            font.draw_original_large(image, font.text_bytes(49), left + 90, top + 108, 119, 42);
            font.draw_original_large(image, font.text_bytes(50), left + 90, top + 208, 87, 42);
            auto name = events.stage_name;
            name.insert(name.begin(), '.');
            auto number = std::to_string(events.stage);
            name.insert(name.begin(), number.begin(), number.end());
            font.draw_original_large(image, name, left + 213, top + 57, 54);
            font.draw_original_wrapped(image, events.victory_objective, left + 213, top + 108, 119, 4, 11, 28, 42);
            font.draw_original_wrapped(image, events.defeat_objective, left + 213, top + 208, 87, 4, 11, 28, 42);
            unsigned npc = 0, friendly = 0, enemy = 0;
            for (const auto& unit : events.units)
            {
                if (!unit.present(battle_->turn()) || (unit.status_flags & 0x20) || !(unit.status_flags & 0x80))
                {
                    continue;
                }
                if (unit.hostile())
                {
                    ++enemy;
                }
                else if (unit.npc_class())
                {
                    ++npc;
                }
                else
                {
                    ++friendly;
                }
            }
            auto outlined = [&](const std::vector<uint8_t>& bytes, int x, unsigned ink)
            {
                for (auto offset : std::array<std::pair<int, int>, 4>{ { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } } })
                {
                    font.draw_original_large(image, bytes, x + offset.first, top + 330 + offset.second, 43);
                }
                font.draw_original_large(image, bytes, x, top + 330, ink);
            };
            outlined(font.text_bytes(19), left + 86, 40);
            outlined({ 'N', 'P', 'C' }, left + 264, 38);
            outlined(font.text_bytes(20), left + 436, 60);
            auto count = [&](unsigned value, int x)
            {
                auto s = std::to_string(value);
                font.draw_original_large(image, { s.begin(), s.end() }, left + x, top + 330, 185);
            };
            count(friendly, 144);
            count(npc, 320);
            count(enemy, 494);
        }
        return image;
    }
    if (summon_map_)
    {
        auto background = summon_map_->draw();
        summon_map_->draw_units(background, summon_roster_, battle_->turn(), animation_elapsed_);
        return background;
    }
    if (teleport_ && teleport_->phase != 0)
    {
        auto rendered = spell_transfer_publish_ ? spell_transfer_roster_ : events.units;
        auto& u = rendered.at(teleport_->target);
        if (teleport_->phase == 1)
        {
            u.status_flags &= ~0x80u;
        }
        map_.draw_units(image, rendered, battle_->turn(), teleport_->pose_time);
        return image;
    }
    if (evacuation_.active())
    {
        auto rendered = events.units;
        if (auto target = evacuation_.target())
        {
            auto& u = rendered.at(*target);
            if (u.action_state == 4)
            {
                u.movement_pose = true;
                u.movement_visual_class = events.movement_class(u);
                u.movement_camera_pose = true;
                u.movement_frame = events.units.at(*target).movement_frame;
            }
        }
        map_.draw_units(image, rendered, battle_->turn(), animation_elapsed_);
        return image;
    }
    if (in_battle() || computer_actions())
    {
        std::vector<Events::Unit> visible;
        auto rendered_units = battle_->render_units(damage_area_poses());
        if (physical_departure_)
        {
            rendered_units[*physical_departure_].hp = 1;
            rendered_units[*physical_departure_].status_flags &= ~0x20u;
        }
        for (const auto& unit : rendered_units)
        {
            if (unit.present(battle_->turn()))
            {
                visible.push_back(unit);
            }
        }
        if (!battle_->animating_movement() && !battle_->combat_feedback_active())
        {
            auto world = map_.try_draw_world(image, rendered_units, battle_->turn(), animation_elapsed_, true);
            if (!world) { report_error(world.error()); }
        }
        draw_secret_markers(image);
        if (in_battle())
        {
            battle_->draw_selection(image, rendered_units, map_.camera_x, map_.camera_y, 0, [&](auto& pixels, auto cell)
                {
                    map_.mask_selection(pixels, cell.x, cell.y);
                    auto result = map_.try_mask_selection_units(pixels, cell.x, cell.y, rendered_units, battle_->turn(), animation_elapsed_, 0);
                    if (!result)
                    {
                        report_error(result.error());
                        std::fill(pixels.begin(), pixels.end(), 0);
                    }
                });
        }
        std::optional<unsigned> reaction;
        const auto& feedback = battle_->combat_feedback();
        if (feedback.phase == s2ne::Feedback::Phase::windup && !feedback.miss && feedback.damage > 0 && feedback.target < rendered_units.size() && rendered_units[feedback.target].movement_pose)
        {
            reaction = unsigned(feedback.target);
        }
        if (groundOverlay) { groundOverlay(image); }
        map_.draw_units(image, rendered_units, battle_->turn(), animation_elapsed_, std::nullopt, reaction);
        if (computer_actions())
        {
            battle_->draw_projectile(image, map_.camera_x, map_.camera_y);
        }
        battle_->render_combat_feedback(events.units, [&](const auto& unit)
            {
                auto [x, y] = map_.screen_position(unit.x, unit.y);
                return Battle::Point{ x, y };
            },
            [&](auto unit, auto, unsigned palette)
            {
                auto flash_units = rendered_units;
                unit.hp = std::max(1, unit.hp);
                flash_units.at(feedback.target) = unit;
                map_.draw_units(image, flash_units, battle_->turn(), animation_elapsed_, palette, std::nullopt, 0, unsigned(feedback.target));
            },
            [&](const std::string& text, int x, int y, unsigned ink, unsigned shadow)
            {
                font.draw_original_large(image, std::vector<uint8_t>(text.begin(), text.end()), x, y, ink, shadow);
            });
        if (in_battle())
        {
            battle_->draw_selection(image, rendered_units, map_.camera_x, map_.camera_y, 1, [&](auto& pixels, auto cell)
                {
                    map_.mask_selection(pixels, cell.x, cell.y);
                    auto result = map_.try_mask_selection_units(pixels, cell.x, cell.y, rendered_units, battle_->turn(), animation_elapsed_, 1, battle_->selected() < 0);
                    if (!result)
                    {
                        report_error(result.error());
                        std::fill(pixels.begin(), pixels.end(), 0);
                    }
                });
        }
        if (worldOnly) { return image; }
        if (commandOverlay && !battle_menu_overlay_ && in_battle() && !battle_->animating_movement() && !battle_->combat_feedback_active() && !skill_visual_active() && !growth_active() && !synchronous_death_active() && (battle_->state() == Battle::State::command || battle_->state() == Battle::State::attack_menu || battle_->state() == Battle::State::item_menu))
        {
            // sub_43AA52 uses CEL 143 (4F729C) at the opposite edge of the selected unit.
            const auto& unit = events.units.at(size_t(battle_->selected()));
            auto position = map_.screen_position(unit.x, unit.y);
            status_panel_side_ = position.second < 240 ? 2 : 1;
            int panel_y = status_panel_side_ == 2 ? 363 : 0;
            sprite(image, sprite_offset(2, 143 - 142), false, 0, panel_y);
            unit_status_.draw(font, image, unit, panel_y);
            draw_status_terrain(font, image, unit, panel_y);
            auto origin = battle_command_origin();
            bool submenu = battle_->state() == Battle::State::attack_menu;
            int shadow_slot = 0;
            int shadow_count = 6;
            if (battle_->state() == Battle::State::item_menu) { shadow_count = 2; }
            else if (submenu) { shadow_count = 8; }
            for (int entry = 0; entry < shadow_count; ++entry)
            {
                unsigned id;
                if (battle_->state() == Battle::State::item_menu) { id = (entry ? 186u : 184u) + unsigned(entry == battle_->item_choice()); }
                else if (submenu)
                {
                    if (!battle_->attack_command_available(events.units, entry)) { continue; }
                    id = Battle::attack_icons[entry] + unsigned(entry == battle_->attack_index());
                }
                else
                {
                    if (!battle_->command_available(events.units, entry)) { continue; }
                    id = Battle::command_icons[entry] + unsigned(entry == battle_->command_index());
                }
                auto shadow = draw_original_cel_shadow(image, cel_, pal_, id, origin.x + shadow_slot * 32, origin.y);
                if (!shadow) { fatal(shadow.error()); }
                ++shadow_slot;
            }
            if (battle_->state() == Battle::State::item_menu)
            {
                for (int choice = 0; choice < 2; ++choice)
                {
                    const unsigned id = choice ? 186u : 184u;
                    const bool selected = choice == battle_->item_choice();
                    sprite(image, sprite_offset(2, id - 142 + unsigned(selected)), false, origin.x + choice * 32, origin.y, true);
                    if (selected) { BattleCaptions::draw(font, image, font.text_bytes(68 + choice), origin.x + choice * 32, origin.y); }
                }
            }
            else if (commandOverlay && submenu)
            {
                int slot = 0;
                for (int attack = 0; attack < 8; ++attack)
                {
                    if (battle_->attack_command_available(events.units, attack))
                    {
                        ++slot;
                    }
                }
                slot = 0;
                for (int attack = 0; attack < 8; ++attack)
                {
                    if (battle_->attack_command_available(events.units, attack))
                    {
                        unsigned id = Battle::attack_icons[attack] + (attack == battle_->attack_index() ? 1u : 0u);
                        sprite(image, sprite_offset(2, id - 142), false, origin.x + slot * 32, origin.y, true);
                        if (attack == battle_->attack_index())
                        {
                            std::optional<Events::ActionRecord> action;
                            for (size_t target = 0; target < events.units.size() && !action; ++target)
                            {
                                action = battle_->executable_action(events.units, size_t(battle_->selected()), target, attack);
                            }
                            BattleCaptions::draw(font, image, BattleCaptions::attack(font, attack, unit, action, caption_items_), origin.x + slot * 32, origin.y);
                        }
                        ++slot;
                    }
                }
            }
            else if (commandOverlay)
            {
                int slot = 0;
                for (int command = 0; command < 6; ++command)
                {
                    if (battle_->command_available(events.units, command))
                    {
                        unsigned id = Battle::command_icons[command];
                        // sub_43AE24 packs enabled entries; sub_43AA52 uses
                        // 32-pixel slots and the selected CEL variant (+1).
                        int variant = (command == battle_->command_index()) ? 1 : 0;
                        sprite(image, sprite_offset(2, id - 142 + variant), false, origin.x + slot * 32, origin.y, true);
                        if (variant)
                        {
                            BattleCaptions::draw(font, image, BattleCaptions::command(font, command, unit.action_points < events.battle_config[8]), origin.x + slot * 32, origin.y);
                        }
                        ++slot;
                    }
                }
            }
        }
        if (commandOverlay && !battle_menu_overlay_ && in_battle() && !battle_->animating_movement() && !battle_->combat_feedback_active() && !skill_visual_active() && (battle_->state() == Battle::State::idle || battle_->state() == Battle::State::movement))
        {
            int status_unit = battle_->hovered_unit(events.units);
            if (status_unit >= 0)
            {
                const auto& unit = events.units.at(size_t(status_unit));
                const auto position = map_.screen_position(unit.x, unit.y);
                if (position.second < 184)
                {
                    status_panel_side_ = 2;
                }
                else if (position.second > 272)
                {
                    status_panel_side_ = 1;
                }
                int panel_y = status_panel_side_ == 2 ? 363 : 0;
                sprite(image, sprite_offset(2, 143 - 142), false, 0, panel_y);
                unit_status_.draw(font, image, unit, panel_y, unit.hostile());
                draw_status_terrain(font, image, unit, panel_y);
            }
            else if (battle_->hovered_cell().x >= 0 && battle_->hovered_cell().y >= 0)
            {
                const auto position = map_.screen_position(battle_->hovered_cell().x, battle_->hovered_cell().y);
                if (position.second < 184)
                {
                    status_panel_side_ = 2;
                }
                else if (position.second > 272)
                {
                    status_panel_side_ = 1;
                }
                const int panel_y = status_panel_side_ == 2 ? 363 : 0;
            }
            else if (battle_->state() == Battle::State::movement && battle_->selected() >= 0)
            {
                const auto& unit = events.units.at(size_t(battle_->selected()));
                const auto position = map_.screen_position(unit.x, unit.y);
                if (position.second < 184)
                {
                    status_panel_side_ = 2;
                }
                else if (position.second > 272)
                {
                    status_panel_side_ = 1;
                }
                const int panel_y = status_panel_side_ == 2 ? 363 : 0;
                sprite(image, sprite_offset(2, 143 - 142), false, 0, panel_y);
                unit_status_.draw(font, image, unit, panel_y, unit.hostile());
                draw_status_terrain(font, image, unit, panel_y);
            }
        }
        if (!battle_menu_overlay_ && in_battle() && battle_->state() == Battle::State::finish_confirm && finish_confirmation_)
        {
            const auto& unit = events.units.at(size_t(battle_->selected()));
            auto [sx, sy] = map_.screen_position(unit.x, unit.y);
            battle_->draw_finish_directions(image, sx - 12, sy - 12, unit.direction);
            finish_confirmation_->draw(image, font);
        }
        if (in_battle())
        {
            battle_->draw_movement_mouse(image);
        }
        return image;
    }
    map_.draw_units(image, story_units, phase_ == Phase::campaign_dialogue ? battle_->turn() : 1, animation_elapsed_);
    if (worldOnly) { return image; }
    if (phase_ == Phase::briefing)
    {
        if (travel_map_) { image = travel_map_->draw(font, false); }
        else if (!briefing_background_.empty()) { image = briefing_background_; }
        else
        {
            std::fill(image.begin(), image.end(), 0);
        }
        for (size_t i = 3; i < image.size(); i += 4)
        {
            image[i] = 255;
        }
        size_t p = 0;
        int x = 58, y = 150;
        const size_t visible = travel_map_ ? briefing_visible_ : briefing_page_.size();
        unsigned units = 0;
        while (p < visible)
        {
            unsigned lead = briefing_page_[p++];
            if (travel_map_)
            {
                if (lead == '*')
                {
                    x = 58;
                    y += 25;
                    units = 0;
                    continue;
                }
                std::vector<uint8_t> glyph{ uint8_t(lead) };
                if (lead > 128 && p < visible) { glyph.push_back(briefing_page_[p++]); }
                std::vector<uint8_t> mask(image.size());
                font.draw_original_large(mask, glyph, x, y, 10);
                const auto color = travel_map_->text_color(10);
                for (size_t pixel = 0; pixel < image.size(); pixel += 4)
                {
                    const unsigned alpha = mask[pixel + 3];
                    for (unsigned component = 0; component < 3; ++component)
                    {
                        image[pixel + component] = uint8_t((unsigned(color[component]) * alpha + unsigned(image[pixel + component]) * (255 - alpha) + 127) / 255);
                    }
                }
                x += lead > 128 ? 24 : 16;
                units += lead > 128 ? 2 : 1;
                if (units >= 40)
                {
                    x = 58;
                    y += 25;
                    units = 0;
                }
                continue;
            }
            if (lead <= 0x80)
            {
                continue;
            }
            if (p >= briefing_page_.size())
            {
                break;
            }
            unsigned color = 56;
            if (travel_map_) { color = 10; }
            else if (!briefing_background_.empty()) { color = 254; }
            font.draw_big5(image, { uint8_t(lead), briefing_page_.at(p++) }, x, y, color);
            x += 24;
            if (x >= 538)
            {
                x = 58;
                y += 25;
            }
        }
        return image;
    }
    if (growth_active() || dialogue_scrolling())
    {
        return image;
    }
    auto line = events.line(event_, std::min(line_, size_t(events.line_count(event_) - 1)));
    int frame_y = 125;
    const auto dialogue_layout = this->dialogue_layout();
    if (dialogue_layout) { frame_y = dialogue_layout->frame_y; }
    sprite(image, sprite_offset(2, 235 - 142), false, 6, frame_y, true);
    if (dialogue_layout)
    {
        const auto& layout = *dialogue_layout;
        sprite(image, sprite_offset(2, layout.arrow_resource - 142), false, layout.arrow_x, layout.arrow_y);
    }
    if (imported_png_portraits_ && line.imported_portrait)
    {
        unit_status_.try_draw_imported_portrait(image, line.imported_portrait, 10, frame_y + 29, false).value();
    }
    else if (line.imported_portrait || (events.s1_rules && line.speaker > 0))
    {
        ResourceReader portraits(dr_portraits_);
        unsigned portraitId = line.imported_portrait;
        if (!portraitId && line.speaker > 0) { portraitId = unsigned(line.speaker); }
        const size_t index = portraitId ? size_t(portraitId - 1) * 2 : portraits.number(0);
        const auto png = root_ / "texture" / "portraits" / (std::to_string(index) + ".png");
        bool drawn = false;
        if (portraitId && events.s1_rules && texture_resources.active() && std::filesystem::is_regular_file(png))
        {
            const auto loaded = texture_resources.load_image("portraits", unsigned(index));
            if (loaded)
            {
                const auto result = texture_resources.draw_group(image, "portraits", unsigned(index), 80 - loaded.value().width / 2, frame_y + 29, {}, nullptr);
                if (!result) { report_error(result.error()); }
                else
                {
                    drawn = result.value();
                }
            }
            else
            {
                report_error(loaded.error());
            }
        }
        if (!drawn)
        {
            if (!portraitId || index >= portraits.number(0)) { fatal("Invalid imported dialogue portrait"); }
            const size_t portrait = portraits.number(2 + size_t(index) * 8, 4);
            const int width = int(portraits.number(portrait + 1)) + 1;
            draw_original_sprite(image, dr_portraits_, dr_palette_, portrait, true, 80 - width / 2, frame_y + 29, ZeroRun::transparent).value();
        }
    }
    else if (!events.s1_rules)
    {
        size_t portrait = sprite_offset(3, unsigned(line.speaker - 1) * 2);
        int portrait_width = int(word(cel_, portrait + 1)) + 1;
        sprite(image, portrait, true, 80 - portrait_width / 2, frame_y + 29);
    }
    font.draw_original_large(image, line.name, 80 - int(line.name.size()) * 6, frame_y + 168, 54);
    if (choosing())
    {
        // 41D426 draws the prompt via 423AC5, not the dialogue typewriter.
        font.draw_original_wrapped(image, line.text, 149, 150, 42, 2, 16, 28);
        for (size_t i = 1; i < events.line_count(event_); ++i)
        {
            font.draw_original_large(image, events.line(event_, i).text, 149, 209 + int(i - 1) * 26, int(i - 1) == selection_ ? 60 : 42);
        }
        if (choice_confirmation_) { choice_confirmation_->draw(image, font); }
    }
    else
    {
        const auto& glyphs = pages_.at(page_);
        const size_t visible = text_animation_ ? std::min(revealed_glyphs_, glyphs.size()) : glyphs.size();
        for (size_t i = 0; i < visible; ++i)
        {
            const auto& glyph = glyphs[i];
            if (glyph.bytes.empty())
            {
                continue;
            }
            bool ascii = glyph.bytes.front() <= 128;
            // 423C6E calls 4235AE directly, without 4239AD's ASCII x+2.
            if (small_font_)
            {
                font.draw_small(image, glyph.bytes, 149 + glyph.x, frame_y + 33 + glyph.y, glyph.color, true);
            }
            else
            {
                font.draw_big5(image, glyph.bytes, 150 + glyph.x, frame_y + 29 + glyph.y + (ascii ? 1 : 0), glyph.color);
            }
        }
        if (page_ + 1 < pages_.size() && !text_revealing())
        {
            sprite(image, sprite_offset(2, 236 - 142), false, 586, frame_y + 183);
        }
    }
    return image;
}
}    //namespace s2ne
