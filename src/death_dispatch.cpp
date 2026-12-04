#include "death_dispatch.h"

namespace s2ne
{
auto DeathDispatch::Plan::settled() const -> bool { return kind != Kind::synchronous_script; }

auto DeathDispatch::inspect(std::span<const Record> records, unsigned role) -> Plan
{
    for (size_t i = 0; i < records.size(); ++i)
    {
        const auto& r = records[i];
        if (r.type != 3 || (r.condition != 2 && r.condition != 7) || r.role != role)
        {
            continue;
        }
        // MOV [record+10h],SAR16 is a SIGNED line count. First matching
        // empty record exits the whole scan, not just this iteration.
        if (int16_t(r.lines) <= 0)
        {
            return { Kind::empty_match, i, 0 };
        }
        // 扩展7保留DR43C69的11h返回；原NE条件2仍返回12h。
        return { Kind::synchronous_script, i, r.condition == 7 ? 0x11u : 0x12u };
    }
    return {};
}

auto DeathDispatch::Stack::active(const Events& e, size_t i) -> bool
{
    int f = e.event_word(i, 3);
    return f >= 1 && f <= 80 && e.flags[size_t(f - 1)] > 0;
}

auto DeathDispatch::Stack::complete(Events& e, size_t i) -> void { e.complete(i); }

auto DeathDispatch::Stack::supported() const -> bool { return supported_; }

auto DeathDispatch::Stack::choice_pending() const -> std::optional<size_t> { return choice_; }

auto DeathDispatch::Stack::finish_choice(Events& e, unsigned selected) -> Result<bool>
{
    if (!choice_) { return Result<bool>::failure(make_error("No synchronous choice pending")); }
    auto chosen = e.try_choose(*choice_, selected);
    if (!chosen) { return chosen; }
    choice_.reset();
    return Result<bool>::success(true);
}

auto DeathDispatch::Stack::presentation_supported(unsigned type, unsigned condition) -> bool
{
    if (type == 12 && (condition == 41 || condition == 42)) { return true; }
    if (type == 12 && (condition == 39 || condition == 40)) { return true; }
    return (type == 8 && condition == 11) || (type == 12 && (condition == 32 || condition == 33 || condition == 34 || condition == 35 || condition == 37 || condition == 38)) || (type == 21 && condition <= 4) || (type == 17 && condition == 0) || (type == 19 && condition == 0) || (type == 10 && condition == 0) || (type == 12 && (condition <= 1 || condition == 10 || condition == 16 || condition == 22 || condition == 27 || condition == 28 || condition == 30)) || (type == 7 && condition == 0) || (type == 6 && condition <= 3) || (type == 8 && (condition == 0 || condition == 2 || condition == 3 || condition == 4 || condition == 9 || condition == 10)) || (type == 11 && (condition == 7 || condition == 9));
}

auto DeathDispatch::Stack::presentation_pending() const -> bool { return presentation_pending_; }

auto DeathDispatch::Stack::finish_presentation() -> bool
{
    if (!presentation_pending_) { return false; }
    presentation_pending_ = false;
    return true;
}

auto DeathDispatch::Stack::location_notice() const -> unsigned { return location_notice_; }

auto DeathDispatch::Stack::finish_location_notice(Events&) -> bool
{
    if (!location_notice_) { return false; }
    location_notice_ = 0;
    return true;
}

auto DeathDispatch::Stack::evacuation_pending() const -> bool { return evacuation_; }

auto DeathDispatch::Stack::finish_evacuation(Events& e) -> bool
{
    if (!evacuation_)
    {
        return false;
    }
    e.complete(completion_);
    evacuation_ = false;
    return true;
}

auto DeathDispatch::Stack::depth() const -> size_t { return frames_.size(); }

DeathDispatch::Stack::Stack(Events& e, size_t death, AudioHandler audio, PresentationHandler presentation) : audio_(std::move(audio)), presentation_(std::move(presentation))
{
    event_count_ = e.event_count();
    if (death >= event_count_) { return; }
    frames_.reserve(event_count_ + 16);
    unsigned f = e.completion_flag(death);
    if (f >= 1 && f <= 80)
    {
        e.flags[f - 1] = 1;
    }
    frames_.push_back({ Routine::death, death });
}

auto DeathDispatch::Stack::next(Events& e) -> std::optional<size_t>
{
    if (evacuation_ || location_notice_ || presentation_pending_ || choice_)
    {
        return std::nullopt;
    }
    while (!frames_.empty())
    {
        auto& f = frames_.back();
        if (f.routine == Routine::death)
        {
            if (f.pc++ == 0)
            {
                return f.index;
            }
            frames_.pop_back();
            frames_.push_back({ Routine::repeat });
            continue;
        }
        if (f.routine == Routine::repeat)
        {
            if (f.pc && !returned_change_)
            {
                frames_.pop_back();
                continue;
            }
            f.pc = 1;
            frames_.push_back({ Routine::flags });
            continue;
        }
        if (f.index >= event_count_ || f.index >= e.event_count())
        {
            returned_change_ = f.routine == Routine::flags && f.changed;
            frames_.pop_back();
            continue;
        }
        if (f.pc == 0)
        {
            const unsigned type = e.type(f.index), condition = e.condition(f.index);
            if (f.routine == Routine::generic && (type == 17 || (type == 21 && active(e, f.index))) && !presentation_)
            {
                report_error(make_error("Synchronous script presentation adapter unavailable type=" + std::to_string(type)));
                supported_ = false;
                frames_.clear();
                return std::nullopt;
            }
            if (f.routine == Routine::generic && active(e, f.index) && type >= 4 && type <= 16 && !(type == 5 && condition <= 4) && !(presentation_ && presentation_supported(type, condition)) && !original_death_state_handler_supported(type, condition) && !(type == 9 && (condition <= 5 || condition == 7 || condition == 8)) && !(type == 13 && (condition == 1 || condition == 2) && audio_) && !(type == 11 && (condition <= 6 || (condition >= 13 && condition <= 20) || ((condition == 11 || condition == 12) && e.campaign_currencies))))
            {
                report_error(make_error("Unsupported synchronous death event=" + std::to_string(f.index) + " type=" + std::to_string(type) + " condition=" + std::to_string(condition)));
                supported_ = false;
                frames_.clear();
                return std::nullopt;
            }
            bool eligible = e.type(f.index) == 9 && e.condition(f.index) == 0 && active(e, f.index);
            if (f.routine == Routine::generic && active(e, f.index) && type == 5 && condition <= 4)
            {
                if (condition == 0)
                {
                    f.pc = 3;
                    choice_ = f.index;
                    return std::nullopt;
                }
                eligible = e.flags[11] == condition;
                if (eligible)
                {
                    e.flags[size_t(e.event_word(f.index, 3) - 1)] = 0;
                    e.flags[11] = 0;
                }
            }
            if (f.routine == Routine::generic && (active(e, f.index) || type == 17 || type == 19) && presentation_ && presentation_supported(type, condition))
            {
                auto presented = presentation_(e, f.index);
                if (!presented)
                {
                    report_error(presented.error());
                    supported_ = false;
                    frames_.clear();
                    return std::nullopt;
                }
                if (presented.value())
                {
                    f.pc = 6;
                    presentation_pending_ = true;
                    return std::nullopt;
                }
            }
            if (f.routine == Routine::generic && active(e, f.index) && original_death_state_handler_supported(type, condition))
            {
                auto handled = original_death_state_handler(e, f.index);
                if (!handled)
                {
                    supported_ = false;
                    frames_.clear();
                    return std::nullopt;
                }
                eligible = handled.value();
            }
            if (f.routine == Routine::generic && type == 9 && (condition <= 5 || condition == 7 || condition == 8))
            {
                eligible = original_flag_predicate(e, f.index).value();
            }
            if (f.routine == Routine::generic && active(e, f.index) && type == 13 && (condition == 1 || condition == 2) && audio_)
            {
                auto played = audio_(e, f.index);
                if (!played)
                {
                    report_error(played.error());
                    supported_ = false;
                    frames_.clear();
                    return std::nullopt;
                }
                eligible = played.value();
            }
            if (f.routine == Routine::generic && active(e, f.index) && e.type(f.index) == 11 && condition != 7)
            {
                if (auto predicate = original_role_predicate(e, f.index))
                {
                    eligible = *predicate;
                }
                else
                {
                    eligible = original_currency_handler(e, f.index);
                }
            }
            f.pc = 1;
            if (eligible)
            {
                f.pc = 2;
                if (int16_t(e.line_count(f.index)) > 0)
                {
                    return f.index;
                }
            }
        }
        if (f.pc == 6)
        {
            f.pc = 2;
            if (int16_t(e.line_count(f.index)) > 0) { return f.index; }
        }
        if (f.pc == 2)
        {
            unsigned flag = e.completion_flag(f.index);
            if (flag == 1 || flag == 3)
            {
                complete(e, f.index);
                location_notice_ = flag;
                completion_ = f.index;
                f.pc = 5;
                return std::nullopt;
            }
            if (flag == 7)
            {
                evacuation_ = true;
                completion_ = f.index;
                f.pc = 5;
                return std::nullopt;
            }
            complete(e, f.index);
            if (f.routine == Routine::flags && flag >= 1 && flag <= 80)
            {
                f.changed = true;
            }
            f.pc = 3;
            //41B9A3 calls41C33E only after a successful handler.
            if (f.routine == Routine::generic)
            {
                frames_.push_back({ Routine::flags });
                continue;
            }
        }
        if (f.pc == 5)
        {
            if (f.routine == Routine::flags)
            {
                f.changed = true;
            }
            f.pc = 3;
            if (f.routine == Routine::generic)
            {
                frames_.push_back({ Routine::flags });
                continue;
            }
        }
        if (f.routine == Routine::flags && f.pc != 4)
        {
            f.pc = 4;
            frames_.push_back({ Routine::generic });
            continue;
        }
        ++f.index;
        f.pc = 0;
    }
    return std::nullopt;
}

auto DeathDispatch::continuation(const Events& events, unsigned role, Stack::AudioHandler audio, Stack::PresentationHandler presentation, bool departure_ready) -> Continuation
{
    auto death = inspect(events, role);
    if (death.settled())
    {
        return { true, {} };
    }
    if (death.native_return == 0x11 && !departure_ready)
    {
        report_error(make_error("Special death departure settlement unavailable"));
        return {};
    }
    // 41FF30按实际旗标进入41B9A3；拒绝由Stack在可达事件处执行，不能扫描无关未激活事件提前拒绝。
    auto storage = std::make_unique<Events>(events);
    auto& staged = *storage;
    prepare_conditions(staged, role);
    Stack stack(staged, death.event, std::move(audio), std::move(presentation));
    for (;;)
    {
        if (auto i = stack.next(staged))
        {
            for (size_t line = 0; line < staged.line_count(*i); ++line)
            {
                auto text = staged.try_line(*i, line);
                if (!text) { return {}; }
            }
        }
        else if (auto choice = stack.choice_pending())
        {
            if (staged.line_count(*choice) < 2) { return {}; }
            for (size_t line = 0; line < staged.line_count(*choice); ++line)
            {
                if (!staged.try_line(*choice, line)) { return {}; }
            }
            // 选择的后续谓词只能在真实输入后决定，不在预检伪选分支。
            break;
        }
        else if (stack.presentation_pending())
        {
            stack.finish_presentation();
        }
        else if (stack.evacuation_pending())
        {
            stack.finish_evacuation(staged);
        }
        else if (stack.location_notice())
        {
            stack.finish_location_notice(staged);
        }
        else
        {
            break;
        }
    }
    if (!stack.supported()) { return {}; }
    // Only the entry is retained for API compatibility, never the scan order.
    return { true, { death.event } };
}

auto DeathDispatch::prepare_conditions(Events& events, unsigned role) -> void
{
    const auto plan = inspect(events, role);
    const size_t end = plan.kind == Kind::none ? events.event_count() : plan.event + 1;
    for (size_t i = 0; i < end; ++i)
    {
        if (events.type(i) != 3 || (events.condition(i) != 5 && events.condition(i) != 6)
            || unsigned(uint16_t(events.event_word(i, 3))) != role || int16_t(events.line_count(i)) <= 0) { continue; }
        // 43C52在角色存在条件之前置旗；不消耗未匹配的死亡记录。
        const unsigned flag = events.completion_flag(i);
        if (flag >= 1 && flag <= events.flags.size()) { events.flags[flag - 1] = 1; }
    }
}

auto DeathDispatch::inspect(const Events& events, unsigned role) -> Plan
{
    std::vector<Record> records;
    records.reserve(events.event_count());
    for (size_t i = 0; i < events.event_count(); ++i)
    {
        unsigned condition = events.condition(i);
        if (events.type(i) == 3 && (condition == 5 || condition == 6))
        {
            const int subject = events.event_word(i, 5);
            const bool present = std::any_of(events.units.begin(), events.units.end(), [subject](const auto& unit)
                {
                    return int(unit.id) == subject && (unit.status_flags & 0xA0) == 0x80;
                });
            const bool eligible = condition == 5 ? present : !present;
            if (eligible || int16_t(events.line_count(i)) <= 0) { condition = 2; }
            else
            {
                condition = 0;
            }
        }
        records.push_back({ events.type(i), condition, unsigned(uint16_t(events.event_word(i, 3))), events.line_count(i) });
    }
    return inspect(records, role);
}
}    //namespace s2ne
