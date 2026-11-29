#pragma once
#include <nlohmann/json.hpp>
#include <cmath>
#include <stdexcept>

namespace dfy::mc {
// 对照原协议来源校验地图时刻、刻率和降水的各自采样范围及读数，无首包字段保持未知。
// 步骤：核对维度覆盖 → 核对各自来源及采样时刻 → 校验可选信号、负载和五秒新鲜度。
inline void verify_world_conditions(const nlohmann::json& sample) {
    const auto& dimension = sample.at("dimension"), &scope = sample.at("weatherScope"), &now = sample.at("readAtMs");
    const auto expected = dimension == "overworld" ? "overworld_packets" :
        dimension == "the_nether" || dimension == "the_end" ? "outside_overworld" : "unknown_dimension";
    if (sample.size() != 12 || scope != expected || !now.is_number_unsigned()) throw std::invalid_argument("MC: invalid conditions coverage");
    for (const std::string_view key : {"clock","ticking","rain","rainLevel","thunderLevel"}) {
        const auto& row = sample.at(key), &state = row.at("state");
        if (state == "unknown" && row.size() == 1) continue;
        const bool clock = key == "clock", ticking = key == "ticking";
        const auto& source = row.at("source"), &at = row.at("sampledAtMs");
        if ((!clock && !ticking && scope != "overworld_packets") || !at.is_number_unsigned() || at > now ||
            row.size() != (clock || ticking ? 5u : 4u)) throw std::invalid_argument("MC: misplaced world condition");
        const bool old_clock = clock && now.get<std::uint64_t>()-at.get<std::uint64_t>() > 5000;
        if (state != (old_clock ? "old_report" : "reported")) throw std::invalid_argument("MC: inconsistent conditions age");
        if (clock) {
            if (source != "update_time" || !row.at("dayTick").is_number_unsigned() || row.at("dayTick") >= 24000 ||
                !row.at("tickDayTime").is_boolean()) throw std::invalid_argument("MC: invalid day tick");
        } else if (ticking) {
            const auto& rate = row.at("targetTicksPerSecond");
            if (source != "set_ticking_state" || !rate.is_number() || rate <= 0 || !std::isfinite(rate.get<double>()) ||
                !row.at("frozen").is_boolean()) throw std::invalid_argument("MC: invalid configured tick rate");
        } else if (key == "rain") {
            const auto& active = row.at("active");
            if (!active.is_boolean() || source != (active.get<bool>() ? "start_raining" : "stop_raining"))
                throw std::invalid_argument("MC: inconsistent precipitation signal");
        } else if (source != (key == "rainLevel" ? "rain_level_change" : "thunder_level_change") ||
            !row.at("value").is_number() || row.at("value") < 0 || row.at("value") > 1)
            throw std::invalid_argument("MC: invalid precipitation level");
    }
}
}
