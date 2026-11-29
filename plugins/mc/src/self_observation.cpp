#include "self_observation.hpp"
#include "effect_evidence.hpp"
#include "partner_effect.hpp"
#include "partner_skills.hpp"
#include "support_evidence.hpp"
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace dfy::mc {
using Json = nlohmann::json;

namespace {
// 判断空气值是否为游戏协议可表示的有符号刻数。
bool air_ticks(const Json& value) {
    return value.is_number_integer() && value >= INT32_MIN && value <= INT32_MAX;
}

// 核对岸边结论对应本人空气包、地形覆盖及可达脚格，保留缺证和明确受阻的区别。
// 步骤：校验对象、时刻和范围 → 按采样完整性核对结论 → 对成功路径复核目标格。
void verify_shore(const Json& sample) {
    const auto& shore = sample.at("shore");
    const auto& area = shore.at("coverage");
    const auto& origin = area.at("origin");
    const auto& air = sample.at("air");
    const bool sampled = air.at("state") == "sampled";
    const auto& visited = area.at("inspected");
    const auto& unknown = area.at("unknown");
    const auto& banks = area.at("candidates");
    if (shore.at("entityId") != sample.at("entityId") || !shore.at("sampledAtMs").is_number_unsigned() ||
        shore.at("sampledAtMs") < sample.at("readAtMs") || shore.contains("airSampledAtMs") != sampled ||
        (sampled && shore.at("airSampledAtMs") != air.at("sampledAtMs")) ||
        (!origin.is_null() && !valid_action_cell(origin)) || area.at("radius") != 4 || area.at("below") != 1 || area.at("above") != 3 ||
        !visited.is_number_unsigned() || visited > 405 || !unknown.is_number_unsigned() || !banks.is_number_unsigned() ||
        unknown > visited || banks > visited || !area.at("boundaryReached").is_boolean())
        throw std::invalid_argument("MC: invalid shoreline sample");
    const auto& state = shore.at("status");
    const auto& reason = shore.at("reason");
    const bool edge = area.at("boundaryReached");
    const auto inside = [&](const Json& cell) {
        if (origin.is_null() || !valid_action_cell(cell)) return false;
        const auto delta = [&](const char* axis) { return cell.at(axis).get<int>()-origin.at(axis).get<int>(); };
        return std::abs(delta("x")) <= 4 && std::abs(delta("z")) <= 4 && delta("y") >= -1 && delta("y") <= 3;
    };
    if ((state == "reachable") != shore.contains("stand")) throw std::invalid_argument("MC: unexpected shoreline stand");
    if (reason == "air_unsampled" && !sampled && state == "unconfirmed" && visited == 0) return;
    if (!sampled) throw std::invalid_argument("MC: shoreline missing self air sample");
    if (state == "unconfirmed" && visited == 0 &&
        (origin.is_null() ? reason == "position_unknown" : reason == "not_in_water" || reason == "actor_cell_conflict" ||
            reason == "terrain_unknown" || (reason == "air_location_unconfirmed" && (!air.contains("waterCell") || !inside(air.at("waterCell")))))) return;
    if (!air.contains("waterCell") || !inside(air.at("waterCell")) || visited == 0)
        throw std::invalid_argument("MC: shoreline outside sampled water");
    if (state == "reachable" && reason == "path_verified" && banks > 0 && inside(shore.at("stand"))) return;
    if (state == "blocked" && unknown == 0 && ((reason == "sealed_volume" && !edge && banks == 0) ||
        (reason == "no_path_in_range" && banks > 0))) return;
    if (state == "unconfirmed" && ((reason == "terrain_unknown" && unknown > 0) || (reason == "path_unconfirmed" && banks > 0) ||
        (reason == "no_bank_in_range" && banks == 0 && edge))) return;
    throw std::invalid_argument("MC: unsupported shoreline conclusion");
}

// 核对客户端物理刻和独立可缺失的接地、垂直速度字段，过期读数不能作为当前运动。
void verify_motion(const Json& motion, std::uint64_t read_at) {
    if (motion.at("state") == "unknown" && motion.size() == 1) return;
    const auto& ground = motion.at("onGround");
    const auto& speed = motion.at("verticalBlocksPerTick");
    if (motion.at("state") != "sampled" || motion.size() != 5 || motion.at("source") != "client.physicsTick" ||
        !motion.at("sampledAtMs").is_number_unsigned() || (!ground.is_null() && !ground.is_boolean()) ||
        (!speed.is_null() && (!speed.is_number() || !std::isfinite(speed.get<double>()))) || (ground.is_null() && speed.is_null()))
        throw std::invalid_argument("MC: invalid self motion sample");
    const auto sampled_at = motion.at("sampledAtMs").get<std::uint64_t>();
    if (sampled_at > read_at || read_at - sampled_at > 250) throw std::invalid_argument("MC: stale self motion sample");
}

// 核对本人生命、空气和运动样本的来源、时间与量纲，未采样字段保持未知。
// 步骤：绑定工作与现场 → 核对服务端源包 → 校验可选的空气记录、运动与岸线。
void verify_vitals(const Json& sample, std::string_view id, const Json& generation) {
    if (sample.at("id").get_ref<const std::string&>() != id || sample.at("generation") != generation ||
        !game_uuid(sample.at("actor")) || !game_resource_name(sample.at("dimension")) || !sample.at("entityId").is_number_unsigned() ||
        sample.at("entityId") > INT32_MAX || !sample.at("readAtMs").is_number_unsigned())
        throw std::invalid_argument("MC: invalid vitals source");
    for (const auto key : {std::string_view("health"),std::string_view("air")}) {
        const auto& reading = sample.at(key);
        if (reading.at("state") == "unknown" && reading.size() == 1) continue;
        if (reading.at("state") != "sampled" || !reading.at("sampledAtMs").is_number_unsigned() ||
            reading.at("sampledAtMs") > sample.at("readAtMs")) throw std::invalid_argument("MC: invalid vitals sample time");
        if (key == "health") {
            if (reading.at("source") != "update_health" || !reading.at("points").is_number() || reading.at("points") < 0 ||
                !reading.at("food").is_number_unsigned() || reading.at("food") > 20)
                throw std::invalid_argument("MC: invalid health sample");
        } else if (reading.at("source") != "entity_metadata.air_supply" || !air_ticks(reading.at("ticks")) ||
            (reading.contains("waterCell") && !valid_action_cell(reading.at("waterCell"))))
            throw std::invalid_argument("MC: invalid air sample");
    }
    if (sample.contains("airEpisode")) verify_air_episode(sample.at("airEpisode"),sample.at("air"));
    if (sample.contains("motion")) verify_motion(sample.at("motion"),sample.at("readAtMs").get<std::uint64_t>());
    if (sample.contains("shore")) verify_shore(sample);
}
}

// 核对原缺氧记录的首末样本、最低读数和恢复证据，单次正读数仅表示恢复中。
// 步骤：复核身份、窗口和数量 → 对照最低值与当前原始读数 → 按阶段核验连续恢复证据。
void verify_air_episode(const Json& event, const Json& air) {
    const auto& phase = event.at("phase");
    const auto& samples = event.at("samples");
    const auto& first = event.at("firstTicks");
    const auto& last = event.at("lastTicks");
    const auto& low = event.at("minimumTicks");
    if (air.at("state") != "sampled" || !event.at("episode").is_number_unsigned() || event.at("episode") == 0 ||
        !samples.is_number_unsigned() || samples == 0 || !event.at("firstAtMs").is_number_unsigned() ||
        !event.at("lastAtMs").is_number_unsigned() || event.at("firstAtMs") > event.at("lastAtMs") ||
        event.at("lastAtMs") > air.at("sampledAtMs") || !air_ticks(first) || !air_ticks(last) || !air_ticks(low) ||
        first > 0 || low > first || low > last || (samples == 1 && (first != last || first != low || event.at("firstAtMs") != event.at("lastAtMs"))))
        throw std::invalid_argument("MC: invalid air episode evidence");
    if (phase != "recovered" && (last != air.at("ticks") || event.at("lastAtMs") != air.at("sampledAtMs")))
        throw std::invalid_argument("MC: stale active air episode");
    if (phase == "depleted" && last <= 0 && !event.contains("recoveryAtMs") && !event.contains("recoveryTicks")) return;
    if ((phase != "recovering" && phase != "recovered") || !event.at("recoveryAtMs").is_number_unsigned() ||
        event.at("recoveryAtMs") < event.at("firstAtMs") || event.at("recoveryAtMs") > event.at("lastAtMs") ||
        !air_ticks(event.at("recoveryTicks")) || event.at("recoveryTicks") <= 0 || air.at("ticks") <= 0 || samples < 2 ||
        (phase == "recovering" && last != event.at("recoveryTicks")) ||
        (phase == "recovered" && (samples < 3 || last <= event.at("recoveryTicks"))))
        throw std::invalid_argument("MC: unconfirmed air recovery");
}

// 按原请求复核本人读数及可选证据，其他观察模式交回各自处理。
// 步骤：核对观察范围 → 绑定身份与生命读数 → 逐项校验所问支撑或效果。
void verify_self_observation(const Json& result, const Json& args, std::string_view id, const Json& generation, bool exited) {
    const auto mode = args.value("mode","");
    const bool self = mode == "vitals" || mode == "support" || mode == "effects";
    if (result.contains("vitals") || (exited && result.at("status") == "done" && self)) {
        const bool filtered = mode == "effects" && args.contains("effect");
        if (!self || args.size() != (filtered ? 2 : 1)) throw std::invalid_argument("MC: unexpected vitals observation");
        const auto& vitals = result.at("vitals");
        verify_vitals(vitals,id,generation);
        if (vitals.contains("support") != (mode == "support")) throw std::invalid_argument("MC: mismatched support scope");
        if (mode == "support") verify_support(vitals);
        if (vitals.contains("effects") != (mode == "effects")) throw std::invalid_argument("MC: mismatched effect scope");
        if (mode == "effects") verify_effects(vitals,args);
    }
}
}
