#pragma once
#include "game_mode.hpp"

namespace dfy::mc {
// 核对服务端游戏模式样本；拨回生存也必须保留新的修订号。
inline bool survival_window(const nlohmann::json& evidence) {
    return same_survival_mode(evidence.at("start"),evidence.at("latest"));
}

// 一次普通放置只确认同一生存模式窗口内准确支付的一份材料，含双格门。
inline void verify_material_payment(const nlohmann::json& mode, const nlohmann::json& before, const nlohmann::json& after) {
    if (!survival_window(mode) || !before.is_number_unsigned() || !after.is_number_unsigned() ||
        before == 0 || before > INT32_MAX || before.get<std::uint64_t>()-1 != after)
        throw std::invalid_argument("MC: placement lacks survival material payment");
}
}
