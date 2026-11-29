#pragma once
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace dfy::mc {
// 同时供只读答复和生存动作核对本人原始模式报告，缺少源包时只允许明确的未知值。
inline void verify_game_mode(const nlohmann::json& sample) {
    const auto& value = sample.at("value");
    if (value == "unknown" && sample.size() == 1) return;
    const auto& source = sample.at("source"), &revision = sample.at("revision");
    if (sample.size() != 4 || (source != "login" && source != "respawn" && source != "change_game_mode") ||
        (value != "survival" && value != "creative" && value != "adventure" && value != "spectator") ||
        !sample.at("sampledAtMs").is_number_unsigned() || !revision.is_number_unsigned() || revision == 0)
        throw std::invalid_argument("MC: invalid current game mode observation");
}

// 普通生存动作必须处于同一权限修订；恢复生存不会清除已发生的模式切换。
inline bool same_survival_mode(const nlohmann::json& start, const nlohmann::json& latest) {
    verify_game_mode(start);
    verify_game_mode(latest);
    if (start.at("value") == "unknown" || latest.at("value") == "unknown") return false;
    if (latest.at("revision") < start.at("revision") || latest.at("sampledAtMs") < start.at("sampledAtMs") ||
        (latest.at("revision") == start.at("revision") && latest.at("value") != start.at("value")))
        throw std::invalid_argument("MC: inconsistent game mode history");
    return start.at("value") == "survival" && latest.at("value") == "survival" && start.at("revision") == latest.at("revision");
}
}
