#pragma once
#include <nlohmann/json_fwd.hpp>
#include <string_view>

namespace dfy::mc {
// 核验本人观察的请求范围及回执，拒绝与工作、本局或所问字段不匹配的样本。
void verify_self_observation(const nlohmann::json& result, const nlohmann::json& args, std::string_view id,
    const nlohmann::json& generation, bool exited);

// 核验当前空气读数对应的缺氧阶段，观察和主动缺氧通知共用同一规则。
void verify_air_episode(const nlohmann::json& event, const nlohmann::json& air);
}
