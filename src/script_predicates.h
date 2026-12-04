#pragma once
#include "events.h"
#include <optional>
namespace s2ne
{
// 原45CDF3先主军后对军，按身份首项返回，不按存活或画面可见性替代。
Events::Unit* original_script_role(Events& events, int id);
const Events::Unit* script_present_role(const Events& events, int id);
int script_percentage_hp(int maximum, int current, int percentage);
int script_fixed_hp(int current, int damage);
int script_event_hp(const Events& events, size_t event, const Events::Unit& unit);
bool script_hp_death_required(const Events& events, size_t event, const Events::Unit& unit);
void script_refresh_role(Events::Unit& unit, unsigned percentage, int carry_limit, bool doubled_mp);
bool original_death_state_handler_supported(unsigned type, unsigned condition);
Result<bool> original_death_state_handler(Events& events, size_t event);
// 原420A3B的1..4读取WORD+5/+7/+9；2/4仅在谓词成功后清除全部有效操作数。
std::optional<bool> original_flag_predicate(Events& events, size_t event);
//4214C1/4214D5: signed word+5 added with native32-bit wrap.
bool original_currency_handler(Events& events, size_t event);
// 4211A3 conditions0..6. False predicates remain pending, not consumed.
std::optional<bool> original_role_predicate(const Events& events, size_t event);
}    //namespace s2ne
