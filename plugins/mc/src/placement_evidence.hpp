#pragma once
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace dfy::mc {
// 核对服务端游戏模式样本；拨回生存也必须保留新的修订号。
inline bool survival_window(const nlohmann::json& evidence) {
    const auto& start = evidence.at("start"), &latest = evidence.at("latest");
    for (const auto* sample : {&start,&latest}) {
        const auto& value = sample->at("value");
        if (value == "unknown" && sample->size() == 1) continue;
        const auto& source = sample->at("source"), &revision = sample->at("revision");
        if (sample->size() != 4 || (source != "login" && source != "respawn" && source != "change_game_mode") ||
            (value != "survival" && value != "creative" && value != "adventure" && value != "spectator") ||
            !sample->at("sampledAtMs").is_number_unsigned() || !revision.is_number_unsigned() || revision == 0)
            throw std::invalid_argument("MC: invalid placement mode observation");
    }
    if (start.at("value") == "unknown" || latest.at("value") == "unknown") return false;
    if (latest.at("revision") < start.at("revision") || latest.at("sampledAtMs") < start.at("sampledAtMs") ||
        (latest.at("revision") == start.at("revision") && latest.at("value") != start.at("value")))
        throw std::invalid_argument("MC: inconsistent placement mode history");
    return start.at("value") == "survival" && latest.at("value") == "survival" && start.at("revision") == latest.at("revision");
}

// 一次普通放置只确认同一生存模式窗口内准确支付的一份材料，含双格门。
inline void verify_material_payment(const nlohmann::json& mode, const nlohmann::json& before, const nlohmann::json& after) {
    if (!survival_window(mode) || !before.is_number_unsigned() || !after.is_number_unsigned() ||
        before == 0 || before > INT32_MAX || before.get<std::uint64_t>()-1 != after)
        throw std::invalid_argument("MC: placement lacks survival material payment");
}
}
