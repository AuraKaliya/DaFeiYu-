#pragma once
#include <nlohmann/json.hpp>
#include <string_view>

namespace dfy::mc {
// 返回声明过的行动参数与实效字段，按同一投影规则登记和取值。
nlohmann::json action_fields(bool definition, const nlohmann::json& args, const nlohmann::json& receipt);
}
