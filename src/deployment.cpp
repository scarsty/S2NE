#include "deployment.h"

namespace s2ne
{
auto Deployment::selected() const -> size_t { return roles_.at(first_ + row_); }

auto Deployment::deployed_count() const -> size_t
{
    return size_t(std::count_if(assignment_.begin(), assignment_.end(), [](int role)
        {
            return role >= 0;
        }));
}

auto Deployment::slot_for(size_t role) const -> int
{
    auto found = std::find(assignment_.begin(), assignment_.end(), int(role));
    return found == assignment_.end() ? -1 : int(found - assignment_.begin());
}

auto Deployment::occupied_cell(size_t slot) const -> bool
{
    const auto& point = slots_.at(slot);
    for (size_t assigned = 0; assigned < assignment_.size(); ++assigned)
    {
        if (assignment_[assigned] >= 0 && slots_[assigned].x == point.x && slots_[assigned].y == point.y) { return true; }
    }
    return false;
}

auto Deployment::assign(size_t role, size_t slot) -> void
{
    assignment_.at(slot) = int(role);
    auto& u = events_.units.at(role);
    const auto& p = slots_.at(slot);
    u.x = p.x;
    u.y = p.y;
    u.direction = p.direction & 3;
    u.animation_action = p.direction >> 2;
    u.status_flags |= 0x80;
}

auto Deployment::cancel_position() -> void
{
    if (before_position_)
    {
        events_.units.at(placing_) = std::move(*before_position_);
        if (before_slot_ >= 0) { assignment_.at(size_t(before_slot_)) = int(placing_); }
    }
    before_position_.reset();
    confirmation_.reset();
    position_ = facing_ = inspect_ = false;
}

auto Deployment::begin_position(size_t role) -> void
{
    placing_ = role;
    before_position_ = events_.units.at(role);
    before_slot_ = slot_for(role);
    if (before_slot_ >= 0) { assignment_.at(size_t(before_slot_)) = -1; }
    events_.units.at(role).status_flags &= ~0x80u;
    position_ = true;
    if (before_slot_ >= 0) { map_.center(before_position_->x, before_position_->y); }
    else
    {
        for (size_t s = 0; s < assignment_.size(); ++s)
        {
            if (assignment_[s] >= 0) { continue; }
            map_.center(slots_[s].x, slots_[s].y);
            break;
        }
    }
    map_.pan(0, 0);
}

auto Deployment::toggle_role() -> void
{
    size_t role = selected();
    int slot = slot_for(role);
    if (slot < 0 && deployed_count() == capacity())
    {
        notice_ = 43;
        return;
    }
    if (slot >= 0 && !fixed_.at(role))
    {
        assignment_.at(size_t(slot)) = -1;
        events_.units.at(role).status_flags &= ~0x80u;
        return;
    }
    begin_position(role);
}

auto Deployment::capture_equipment() -> Result<bool>
{
    auto restored = SaveBridge::try_restore(root_, raw_);
    if (!restored) { return Result<bool>::failure(restored.error()); }
    auto next = std::move(restored).value().events;
    for (size_t i = 0; i < raw_.groups[0].units.size(); ++i)
    {
        auto& u = next.units.at(i);
        const auto& prior = events_.units.at(i);
        u.x = prior.x;
        u.y = prior.y;
        u.direction = prior.direction;
        u.animation_action = prior.animation_action;
        u.status_flags = prior.status_flags;
    }
    events_.units.swap(next.units);
    return Result<bool>::success(true);
}

auto Deployment::activate() -> void
{
    switch (option_)
    {
    case 0:
        for (size_t s = 0; s < assignment_.size() && deployed_count() < capacity(); ++s)
        {
            if (assignment_[s] >= 0 || occupied_cell(s)) { continue; }
            auto found = std::find_if(roles_.begin(), roles_.end(), [&](size_t role)
                {
                    return slot_for(role) < 0 && int(events_.units[role].id) == slots_[s].role;
                });
            if (found == roles_.end())
            {
                found = std::find_if(roles_.begin(), roles_.end(), [&](size_t role)
                    {
                        return slot_for(role) < 0;
                    });
            }
            if (found == roles_.end()) { break; }
            assign(*found, s);
        }
        done_ = true;
        break;
    case 1:
        position_ = inspect_ = true;
        map_.center(events_.units[selected()].x, events_.units[selected()].y);
        break;
    case 2:
        if (deployed_count() <= 1) { confirmation_.emplace(root_, font_, 6, 280, 260, true); }
        else
        {
            done_ = true;
        }
        break;
    case 3: confirmation_.emplace(root_, font_, 6, 390, 260, false); break;
    case 4:
    {
        auto captured = SaveBridge::try_capture(events_, 1, { map_.camera_x, map_.camera_y }, &raw_);
        if (!captured)
        {
            report_error(captured.error());
            return;
        }
        raw_ = std::move(captured).value();
        auto menu = ArmyEquipmentMenu::create(root_, raw_, false, disc_);
        if (!menu)
        {
            report_error(menu.error());
            return;
        }
        equipment_.emplace(std::move(menu).value());
        break;
    }
    }
}

auto Deployment::resolve_confirmation() -> void
{
    if (!confirmation_ || !confirmation_->result()) { return; }
    bool yes = *confirmation_->result();
    confirmation_.reset();
    if (facing_)
    {
        if (!yes)
        {
            cancel_position();
            return;
        }
        auto p = cursor_;
        for (size_t s = 0; s < assignment_.size(); ++s)
        {
            if (assignment_[s] < 0 && !occupied_cell(s) && slots_[s].x == p.x && slots_[s].y == p.y)
            {
                unsigned direction = events_.units.at(placing_).direction;
                assign(placing_, s);
                events_.units.at(placing_).direction = direction;
                break;
            }
        }
        before_position_.reset();
        position_ = facing_ = false;
        if (deployed_count() == capacity() || deployed_count() == roles_.size())
        {
            buttons_ = true;
            option_ = 2;
        }
    }
    else if (option_ == 2) { done_ = yes; }
    else if (option_ == 3 && yes)
    {
        auto captured = SaveBridge::try_capture(events_, 1, { map_.camera_x, map_.camera_y }, &raw_);
        if (!captured)
        {
            report_error(captured.error());
            return;
        }
        auto staged = std::move(captured).value();
        auto equipped = Equipment(root_).try_auto_equip(staged);
        if (!equipped)
        {
            report_error(equipped.error());
            return;
        }
        auto baseline = raw_;
        raw_ = std::move(staged);
        auto updated = capture_equipment();
        if (!updated)
        {
            raw_ = std::move(baseline);
            report_error(updated.error());
        }
    }
}

auto Deployment::inspect_role() -> void
{
    for (const auto& u : events_.units)
    {
        if (!u.active() || u.x != cursor_.x || u.y != cursor_.y) { continue; }
        auto background = map_.draw();
        map_.draw_units(background, events_.units, 1, 0);
        report_.emplace(root_, BattleReports::Page::detail, events_, std::vector<BattleReports::Entry>{ { u, u.hostile() } }, background);
        report_->close_to_battle();
        break;
    }
}

auto Deployment::navigate(bool right) -> void
{
    if (buttons_)
    {
        option_ = (option_ + (right ? 1 : 4)) % 5;
        return;
    }
    if (right && first_ + row_ + 1 < roles_.size())
    {
        if (row_ < 4) { ++row_; }
        else
        {
            ++first_;
        }
    }
    else if (!right)
    {
        if (row_) { --row_; }
        else if (first_) { --first_; }
    }
}

auto Deployment::outline(std::vector<uint8_t>& image, int left, int top, int right, int bottom, unsigned color) const -> void
{
    for (int y = std::max(0, top); y <= std::min(479, bottom); ++y)
    {
        for (int x = std::max(0, left); x <= std::min(639, right); ++x)
        {
            if (x != left && x != right && y != top && y != bottom) { continue; }
            size_t p = (size_t(y) * 640 + x) * 4;
            for (unsigned c = 0; c < 3; ++c) { image[p + c] = vga_to_u8(palette_[color * 3 + c]); }
            image[p + 3] = 255;
        }
    }
}

Deployment::Deployment(const std::filesystem::path& root, Events events, Save::State raw, Disc disc) : root_(root), disc_(disc), font_(root), graphics_(root, disc), map_(root, disc), events_(std::move(events)), raw_(std::move(raw))
{
    auto picker = Battle::try_load(root, events_.map_id, disc);
    if (!picker) { fatal(picker.error()); }
    picker_.emplace(std::move(picker).value());
    slots_ = events_.deployment_slots();
    if (events_.stage >= 201)
    {
        for (const auto& slot : slots_)
        {
            if (!picker_->skill_area_cell({ slot.x, slot.y }))
            {
                fatal("Third-route deployment cell is not legal x=" + std::to_string(slot.x) + " y=" + std::to_string(slot.y)
                    + " map=" + std::to_string(events_.map_id));
            }
        }
    }

    fixed_.resize(events_.units.size());
    for (size_t i = 0; i < raw_.groups[0].units.size(); ++i)
    {
        auto& u = events_.units.at(i);
        // 4414FC(mode=1)：0x20、0x40、控制类型1和0x10均不列入出阵候选。
        if (!(u.status_flags & 0x70) && u.behavior != 1 && word(raw_.groups[0].units[i], 8) != 1)
        {
            roles_.push_back(i);
            // 原4414FC(mode=1)只重建可部署候选的登场状态。
            u.status_flags &= ~0x80u;
        }
    }
    if (roles_.empty() || slots_.empty())
    {
        if (events_.stage >= 201)
        {
            fatal("Third-route deployment requires a nonempty roster and deployment slots");
        }
        done_ = true;
        return;
    }
    assignment_.assign(slots_.size(), -1);
    if (events_.stage >= 201)
    {
        size_t mandatory_count = 0;
        for (size_t role : roles_)
        {
            const int id = int(events_.units[role].id);
            if (id == 11 || id == 1)
            {
                if (mandatory_count >= capacity()) { fatal("Third-route deployment has no slot for protagonist"); }
                assign(role, mandatory_count);
                fixed_[role] = true;
                ++mandatory_count;
            }
        }
    }
    // 原44AED2先保留指定角色；没有指定角色时仅默认第一人出阵。
    for (size_t s = 0; s < assignment_.size(); ++s)
    {
        if (!slots_[s].fixed) { continue; }
        for (size_t role : roles_)
        {
            if (slot_for(role) < 0 && int(events_.units[role].id) == slots_[s].role)
            {
                assign(role, s);
                fixed_[role] = true;
                break;
            }
        }
    }
    if (!deployed_count()) { assign(roles_.front(), 0); }
    if (capacity() == 1) { done_ = true; }
    palette_ = read_shared_resource(root / "SUPERSP.PAL").value();
    cells_ = DiscResources(root).dat_entry(disc, 7);
    auto icons = DiscResources(root).dat_entry(disc, 5);
    size_t placement = dword(icons, 2 + 33 * 8);
    if (word(icons, placement) != 63 || word(icons, placement + 2) != 31) { fatal("Invalid original deployment placement cell"); }
    placement_cell_.assign(icons.begin() + placement + 4, icons.begin() + placement + 2052);
    for (size_t i = 0; i < 2; ++i) { backgrounds_[i] = dword(cells_, 2 + i * 8); }
    map_.load(events_.map_id);
    picker_->set_mask_surfaces(true);
}

auto Deployment::capacity() const -> size_t { return std::min(slots_.size(), roles_.size()); }

auto Deployment::done() const -> bool { return done_; }

auto Deployment::positioning() const -> bool { return position_; }

auto Deployment::facing() const -> bool { return facing_; }

auto Deployment::roles() const -> const std::vector<size_t>& { return roles_; }

auto Deployment::assignments() const -> const std::vector<int>& { return assignment_; }

auto Deployment::events() const -> const s2ne::Events& { return events_; }

auto Deployment::raw() const -> const s2ne::Save::State& { return raw_; }

auto Deployment::slots() const -> const std::vector<s2ne::Events::DeploymentSlot>& { return slots_; }

auto Deployment::cell_screen(int x, int y) const -> std::pair<int, int>
{
    auto result = map_.try_screen_position(x, y);
    if (!result)
    {
        const auto [width, height] = map_.dimensions();
        fatal("Invalid third-route deployment cell x=" + std::to_string(x) + " y=" + std::to_string(y) + " map="
            + std::to_string(events_.map_id) + " dimensions=" + std::to_string(width) + "x" + std::to_string(height));
    }
    return std::move(result).value();
}

auto Deployment::selected_role() const -> size_t { return selected(); }

auto Deployment::option() const -> size_t { return option_; }

auto Deployment::select_option(size_t option) -> bool
{
    if (done_ || equipment_ || report_ || confirmation_ || position_ || notice_ || option > 4) { return false; }
    buttons_ = true;
    option_ = option;
    activate();
    return true;
}

auto Deployment::select_role(size_t role) -> bool
{
    if (done_ || equipment_ || report_ || confirmation_ || position_ || notice_) { return false; }
    auto found = std::find(roles_.begin(), roles_.end(), role);
    if (found == roles_.end()) { return false; }
    first_ = size_t(found - roles_.begin());
    row_ = 0;
    buttons_ = false;
    toggle_role();
    return true;
}

auto Deployment::select_cell(Battle::Point cell) -> bool
{
    if (!position_ || facing_ || inspect_ || confirmation_) { return false; }
    bool available = false;
    for (size_t s = 0; s < assignment_.size(); ++s)
    {
        if (assignment_[s] < 0 && !occupied_cell(s) && slots_[s].x == cell.x && slots_[s].y == cell.y)
        {
            available = true;
            break;
        }
    }
    if (!available) { return false; }
    cursor_ = cell;
    choose_position();
    return facing_;
}

auto Deployment::respond_confirmation(bool yes) -> bool
{
    if (!confirmation_) { return false; }
    if (yes) { confirmation_->confirm(); }
    else
    {
        confirmation_->cancel();
    }
    resolve_confirmation();
    return true;
}

auto Deployment::confirmation_pending() const -> bool { return confirmation_.has_value(); }

auto Deployment::frame_presented() -> void
{
    if (equipment_) { equipment_->frame_presented(); }
}

auto Deployment::scan(unsigned code) -> void
{
    if (done_) { return; }
    if (equipment_)
    {
        auto baseline = raw_;
        equipment_->scan(code, raw_);
        if (equipment_->take_changed())
        {
            auto changed = capture_equipment();
            if (!changed)
            {
                raw_ = std::move(baseline);
                report_error(changed.error());
            }
        }
        if (equipment_->closed()) { equipment_.reset(); }
        return;
    }
    if (notice_)
    {
        notice_ = 0;
        return;
    }
    if (confirmation_)
    {
        if (facing_ && (code == 0x47 || code == 0x49 || code == 0x4F || code == 0x51))
        {
            auto& direction = events_.units.at(placing_).direction;
            if (code == 0x47) { direction = 3; }
            if (code == 0x49) { direction = 2; }
            if (code == 0x4F) { direction = 0; }
            if (code == 0x51) { direction = 1; }
            return;
        }
        if (code == 1) { confirmation_->cancel(); }
        if (code == 0x0F || code == 0x4B || code == 0x4D) { confirmation_->toggle(); }
        if (code == 0x1C || code == 0x39) { confirmation_->confirm(); }
        resolve_confirmation();
        return;
    }
    if (report_)
    {
        report_->event({ 1, 0, 0, 0, code });
        if (report_->page() == BattleReports::Page::closed) { report_.reset(); }
        return;
    }
    if (position_)
    {
        if (code == 1) { cancel_position(); }
        if (code == 0x4B) { map_.pan(-32, 0); }
        if (code == 0x4D) { map_.pan(32, 0); }
        if (code == 0x48) { map_.pan(0, -16); }
        if (code == 0x50) { map_.pan(0, 16); }
        if (code == 0x1C || code == 0x39)
        {
            if (inspect_) { inspect_role(); }
            else
            {
                choose_position();
            }
        }
        return;
    }
    if (code == 0x48 || code == 0x50 || code == 0x0F) { buttons_ = !buttons_; }
    if (code == 0x4B) { navigate(false); }
    if (code == 0x4D) { navigate(true); }
    if (code == 0x1C || code == 0x39)
    {
        if (buttons_) { activate(); }
        else
        {
            toggle_role();
            if (!position_ && (deployed_count() == capacity() || deployed_count() == roles_.size()))
            {
                buttons_ = true;
                option_ = 2;
            }
        }
    }
}

auto Deployment::choose_position() -> void
{
    if (inspect_ || facing_) { return; }
    for (size_t s = 0; s < assignment_.size(); ++s)
    {
        if (assignment_[s] < 0 && !occupied_cell(s) && slots_[s].x == cursor_.x && slots_[s].y == cursor_.y)
        {
            auto& u = events_.units.at(placing_);
            u.x = cursor_.x;
            u.y = cursor_.y;
            u.status_flags |= 0x80;
            auto point = map_.screen_position(u.x, u.y);
            confirmation_.emplace(root_, font_, 6, 320 - graphics_.panel_width(197) / 2, std::clamp(point.second + 50, 0, 430), true);
            facing_ = true;
            break;
        }
    }
}

auto Deployment::mouse(int x, int y, bool left, bool right) -> void
{
    if (done_) { return; }
    if (equipment_)
    {
        auto baseline = raw_;
        equipment_->mouse(float(x), float(y), left, right, raw_);
        if (equipment_->take_changed())
        {
            auto updated = capture_equipment();
            if (!updated)
            {
                raw_ = std::move(baseline);
                report_error(updated.error());
            }
        }
        if (equipment_->closed()) { equipment_.reset(); }
        return;
    }
    if (notice_)
    {
        if (left || right) { notice_ = 0; }
        return;
    }
    if (confirmation_)
    {
        if (right) { confirmation_->cancel(); }
        else
        {
            if (facing_ && left)
            {
                auto point = map_.screen_position(events_.units.at(placing_).x, events_.units.at(placing_).y);
                int left_edge = point.first - 12, top = point.second - 12;
                if (x >= left_edge - 4 && x <= left_edge + 96 && y >= top - 4 && y <= top + 60)
                {
                    auto& direction = events_.units.at(placing_).direction;
                    if (x <= left_edge + 48 && y <= top + 28) { direction = 3; }
                    else if (y <= top + 28) { direction = 2; }
                    else if (x <= left_edge + 44) { direction = 0; }
                    else if (x <= left_edge + 92) { direction = 1; }
                }
            }
            confirmation_->mouse(float(x), float(y), left);
        }
        resolve_confirmation();
        return;
    }
    if (report_)
    {
        report_->event({ 8, x, y, unsigned(left) | (unsigned(right) << 1) });
        if (report_->page() == BattleReports::Page::closed) { report_.reset(); }
        return;
    }
    if (position_)
    {
        if (right)
        {
            cancel_position();
            return;
        }
        map_.edge_scroll(float(x), float(y));
        cursor_ = picker_->pick_surface(float(x), float(y), map_.camera_x, map_.camera_y);
        picker_->hover(events_.units, cursor_);
        if (left)
        {
            if (inspect_) { inspect_role(); }
            else
            {
                choose_position();
            }
        }
        return;
    }
    if (x >= 18 && x < 620 && y >= 5 && y <= 196)
    {
        size_t row = size_t((x - 18) / 122);
        if (first_ + row < roles_.size())
        {
            row_ = row;
            buttons_ = false;
            if (left) { scan(0x39); }
        }
    }
    else if (y >= 213 && y <= 243)
    {
        static constexpr std::array<std::pair<int, int>, 5> ranges{ { { 13, 119 }, { 124, 231 }, { 236, 343 }, { 349, 455 }, { 460, 567 } } };
        for (size_t i = 0; i < ranges.size(); ++i)
        {
            if (x >= ranges[i].first && x <= ranges[i].second)
            {
                buttons_ = true;
                option_ = i;
                if (left) { activate(); }
                break;
            }
        }
        if (left && x >= 572 && x <= 597)
        {
            buttons_ = false;
            navigate(false);
        }
        if (left && x >= 600 && x <= 626)
        {
            buttons_ = false;
            navigate(true);
        }
    }
}

auto Deployment::prepare_commit() const -> Result<Save::State>
{
    if (!done_) { return Result<Save::State>::failure(make_error("Original deployment has not been confirmed")); }
    return SaveBridge::try_capture(events_, 1, { map_.camera_x, map_.camera_y }, &raw_);
}

auto Deployment::wide_frame(const std::vector<uint8_t>& center) -> std::vector<uint8_t>
{
    if (WideViewport::width == 640 && WideViewport::height == 480)
    {
        return center;
    }
    if (!position_)
    {
        std::vector<uint8_t> image(WideViewport::bytes());
        paste_page_center(image, center);
        return image;
    }
    Map::SliceGuard restore(map_);
    map_.camera_x -= ui_offset_x();
    map_.camera_y -= ui_offset_y();
    auto image = map_.draw(WideViewport::width, WideViewport::height);
    for (const auto& slot : slots_)
    {
        auto bitmap = placement_cell_;
        map_.mask_selection(bitmap, slot.x, slot.y);
        auto screen = map_.screen_position(slot.x, slot.y);
        for (int y = 0; y < 32; ++y)
        {
            for (int x = 0; x < 64; ++x)
            {
                unsigned color = bitmap[size_t(y) * 64 + x];
                int dx = screen.first + x, dy = screen.second + y;
                if (!color || dx < 0 || dx >= WideViewport::width || dy < 0 || dy >= WideViewport::height) { continue; }
                size_t p = (size_t(dy) * size_t(WideViewport::width) + size_t(dx)) * 4;
                for (unsigned c = 0; c < 3; ++c) { image[p + c] = vga_to_u8(palette_[color * 3 + c]); }
            }
        }
    }
    picker_->draw_selection(image, events_.units, map_.camera_x, map_.camera_y, 0, [&](auto& bitmap, auto cell)
        {
            map_.mask_selection(bitmap, cell.x, cell.y);
        });
    map_.draw_units(image, events_.units, 1, 0);
    picker_->draw_selection(image, events_.units, map_.camera_x, map_.camera_y, 1, [&](auto& bitmap, auto cell)
        {
            map_.mask_selection(bitmap, cell.x, cell.y);
        });
    paste_page_center(image, center);
    return image;
}

auto Deployment::draw(bool world_only, FullWidthCanvas* canvas) -> std::vector<uint8_t>
{
    if (!world_only && equipment_) { return equipment_->draw(raw_, canvas); }
    if (!world_only && report_) { return report_->draw(canvas); }
    std::vector<uint8_t> image(640 * 480 * 4);
    if (position_)
    {
        image = map_.draw();
        for (const auto& slot : slots_)
        {
            auto bitmap = placement_cell_;
            map_.mask_selection(bitmap, slot.x, slot.y);
            auto screen = map_.screen_position(slot.x, slot.y);
            for (int y = 0; y < 32; ++y)
            {
                for (int x = 0; x < 64; ++x)
                {
                    unsigned color = bitmap[size_t(y) * 64 + x];
                    int dx = screen.first + x, dy = screen.second + y;
                    if (!color || dx < 0 || dx >= 640 || dy < 0 || dy >= 480) { continue; }
                    size_t p = (size_t(dy) * 640 + dx) * 4;
                    for (unsigned c = 0; c < 3; ++c) { image[p + c] = vga_to_u8(palette_[color * 3 + c]); }
                }
            }
        }
        picker_->draw_selection(image, events_.units, map_.camera_x, map_.camera_y, 0, [&](auto& bitmap, auto cell)
            {
                map_.mask_selection(bitmap, cell.x, cell.y);
            });
        map_.draw_units(image, events_.units, 1, 0);
        picker_->draw_selection(image, events_.units, map_.camera_x, map_.camera_y, 1, [&](auto& bitmap, auto cell)
            {
                map_.mask_selection(bitmap, cell.x, cell.y);
            });
    }
    else
    {
        auto drawn = draw_original_sprite(image, cells_, palette_, backgrounds_[0], true, 0, 0, ZeroRun::transparent);
        if (!drawn) { fatal(drawn.error()); }
        for (size_t n = 0; n < 5 && first_ + n < roles_.size(); ++n)
        {
            size_t role = roles_[first_ + n];
            const auto& u = events_.units[role];
            int x = 75 + int(n) * 122;
            graphics_.role_portrait(image, u.portrait, x - 48, 8);

            font_.draw_original_large(image, u.name, x - int(u.name.size()) * 6, 142, slot_for(role) >= 0 ? 42 : 54);
            font_.draw_original_large(image, u.profession, x - int(u.profession.size()) * 6, 171, slot_for(role) >= 0 ? 42 : 54);
        }
        const auto& u = events_.units[selected()];
        auto display = std::vector<Events::Unit>{ u };
        display[0].status_flags = 0x80;
        display[0].first_turn = 1;
        display[0].last_turn = 0;
        display[0].x = display[0].y = 1;
        display[0].direction = 0;
        display[0].animation_action = 0;
        display[0].movement_pose = false;
        auto scratch = map_.draw();
        map_.draw_units(scratch, display, 1, 0);
        auto bounds = map_.unit_bitmap_bounds(0);
        graphics_.role_bitmap(image, map_.unit_source_bitmap(0), bounds[2], bounds[3], 135 - bounds[2] / 2, 435 - bounds[3]);
        const std::array<int, 4> current{ u.hp, u.mp, u.st, u.max_action_points };
        const std::array<int, 4> limits{ u.max_hp, u.max_mp, u.max_st, u.base_action_points };
        for (size_t row = 0; row < 4; ++row)
        {
            static constexpr std::array<const char*, 4> labels{ "HP", "MP", "ST", "AP" };
            std::string label = labels[row];
            int y = 317 + int(row) * 17;
            font_.draw_small(image, { label.begin(), label.end() }, 273, y, 187, true);
            auto value = std::to_string(current[row]);
            font_.draw_small(image, { value.begin(), value.end() }, 444, y, 79, true);
            font_.draw_small(image, { '/' }, 476, y, 79, true);
            value = std::to_string(limits[row]);
            if (row == 3 && u.carry_points > 0) { value += "+" + std::to_string(u.carry_points); }
            font_.draw_small(image, { value.begin(), value.end() }, 484, y, 79, true);
            if (current[row] < limits[row] || !current[row])
            {
                int gap = UnitStatus::missing_bar(current[row], limits[row]);
                for (int line = 0; line < 6; ++line)
                {
                    unsigned color = 46;
                    if (!line) { color = 221; }
                    else if (line < 3) { color = 43; }
                    for (int x = std::max(0, 419 - gap); x <= 419; ++x)
                    {
                        size_t p = (size_t(322 + int(row) * 17 + line) * 640 + x) * 4;
                        for (unsigned c = 0; c < 3; ++c) { image[p + c] = vga_to_u8(palette_[color * 3 + c]); }
                    }
                }
            }
        }
        const std::array<int, 6> values{ u.attack_limit, u.defense_limit, u.strikeback, u.sp, u.tactics, u.fencing };
        const std::array<unsigned, 6> labels{ 7, 8, 10, 11, 9, 12 };
        for (size_t n = 0; n < values.size(); ++n)
        {
            int x = 308 + int(n / 3) * 65, y = 394 + int(n % 3) * 22;
            font_.draw_small(image, font_.text_bytes(labels[n]), x, y, 54, true);
            auto value = std::to_string(values[n]);
            int offset = 0;
            if (n % 3 == 0) { offset = 1; }
            else if (n % 3 == 2) { offset = -1; }
            font_.draw_small(image, { value.begin(), value.end() }, x + 38, y + offset, 201, true);
        }
        auto level = std::to_string(u.level) + " ";
        auto level_text = std::vector<uint8_t>(level.begin(), level.end());
        auto suffix = font_.text_bytes(113);
        level_text.insert(level_text.end(), suffix.begin(), suffix.end());
        font_.draw_original_large(image, level_text, 135 - int(level_text.size()) * 6, 448, 108);
        int equipment_y = 319;
        Shop items(root_);
        for (unsigned id : u.equipment)
        {
            if (!id) { continue; }
            font_.draw_small(image, items.name(id), 527, equipment_y, 56, true);
            equipment_y += 22;
        }
        for (size_t i = 0; i < 5; ++i)
        {
            auto label = font_.text_bytes(187 + unsigned(i));
            font_.draw_original_large(image, label, 65 + int(i) * 112 - int(label.size()) * 6, 217, 108);
        }
        font_.draw_original_large(image, font_.text_bytes(185), 254, 265, 42);
        font_.draw_original_large(image, font_.text_bytes(186), 449, 265, 42);
        auto ordinal = std::to_string(first_ + row_ + 1) + "/" + std::to_string(roles_.size());
        font_.draw_original_large(image, { ordinal.begin(), ordinal.end() }, 357, 265, 57);
        auto count = std::to_string(deployed_count()) + "/" + std::to_string(capacity());
        font_.draw_original_large(image, { count.begin(), count.end() }, 551, 265, 57);
        outline(image, 17 + int(row_) * 122, 5, 132 + int(row_) * 122, 197, 59);
        outline(image, 16 + int(row_) * 122, 4, 133 + int(row_) * 122, 198, 59);
        if (buttons_) { outline(image, 12 + int(option_) * 112, 213, 119 + int(option_) * 112, 243, 59); }
    }
    if (!world_only && notice_)
    {
        graphics_.shared_panel(image, 0x4F72C8, 160, 88);
        font_.draw_original_large(image, font_.text_bytes(notice_), 176, 100, 42);
    }
    if (!world_only && confirmation_)
    {
        if (facing_)
        {
            const auto& u = events_.units.at(placing_);
            auto point = map_.screen_position(u.x, u.y);
            picker_->draw_finish_directions(image, point.first - 12, point.second - 12, u.direction);
        }
        confirmation_->draw(image, font_);
    }
    return image;
}
}    //namespace s2ne
