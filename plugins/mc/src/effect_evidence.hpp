#pragma once
#include "partner_effect.hpp"
#include <cstdint>
#include <set>
#include <stdexcept>

namespace dfy::mc {
// 效果名使用当前注册表导出的无前缀 snake_case 标识。
inline bool valid_effect_name(const nlohmann::json& field) {
    if (!field.is_string()) return false;
    const auto& name = field.get_ref<const std::string&>();
    return !name.empty() && name.front() >= 'a' && name.front() <= 'z' && item_name(name) == name;
}

// 核对本人效果的名称过滤、收包时间、有限历史和标称时长估算，明确区分移除与预计到期。
// 步骤：绑定查询和覆盖 → 检查原包身份、时序与去重 → 重算预计余刻 → 只认移除包给出的结束。
inline void verify_effects(const nlohmann::json& vitals, const nlohmann::json& args) {
    const auto& effects = vitals.at("effects");
    const auto& target = effects.at("target");
    const auto& entries = effects.at("entries");
    if (effects.size() != 5 || effects.at("timing") != "nominal_20tps" ||
        (args.contains("effect") ? !valid_effect_name(target) || target != args.at("effect") : !target.is_null()) ||
        !entries.is_array() || entries.size() > 8 || !effects.at("omitted").is_number_unsigned() || effects.at("omitted") > 248 ||
        (effects.at("omitted") != 0 && entries.size() != 8) || (!target.is_null() && entries.size() > 1))
        throw std::invalid_argument("MC: invalid effect query coverage");
    if (effects.at("coverage") != "observed_registered_packets") {
        if (entries.empty() && (effects.at("coverage") == "unavailable" ||
            (!target.is_null() && effects.at("coverage") == "unregistered_name"))) return;
        throw std::invalid_argument("MC: invalid effect availability");
    }
    const auto read_at = vitals.at("readAtMs").get<std::uint64_t>();
    auto latest = read_at;
    std::set<unsigned> ids;
    std::set<std::string> names;
    for (const auto& entry : entries) {
        const auto& name = entry.at("name");
        if (!valid_effect_name(name) || (!target.is_null() && name != target) || !entry.at("id").is_number_unsigned() ||
            entry.at("id") > 255 || !ids.insert(entry.at("id").get<unsigned>()).second ||
            !names.insert(name.get<std::string>()).second || !entry.at("sampledAtMs").is_number_unsigned() || entry.at("sampledAtMs") > latest)
            throw std::invalid_argument("MC: invalid actor effect packet");
        latest = entry.at("sampledAtMs").get<std::uint64_t>();
        if (entry.size() == 5 && entry.at("state") == "removed" && entry.at("source") == "remove_entity_effect") continue;
        const auto& duration = entry.at("durationTicks");
        if (entry.size() != 8 || entry.at("source") != "entity_effect" || !entry.at("amplifier").is_number_unsigned() ||
            entry.at("amplifier") > INT32_MAX || !duration.is_number_integer() || duration < -1 || duration > INT32_MAX)
            throw std::invalid_argument("MC: invalid applied effect");
        const auto& remaining = entry.at("estimatedRemainingTicks");
        if (duration == -1 && remaining.is_null() && entry.at("state") == "observed") continue;
        if (duration == -1 || !remaining.is_number_unsigned()) throw std::invalid_argument("MC: invalid effect estimate");
        const auto elapsed = (read_at-latest)/50, ticks = duration.get<std::uint64_t>();
        const auto expected = ticks > elapsed ? ticks-elapsed : 0;
        if (remaining != expected || entry.at("state") != (expected ? "observed" : "expiry_unconfirmed"))
            throw std::invalid_argument("MC: inconsistent effect lifetime");
    }
}
}
