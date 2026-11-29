#pragma once
#include "partner_effect.hpp"
#include "partner_skills.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>

namespace dfy::mc {
// 对照同一物理刻的接地标记、足底范围和碰撞盒，验证每个可见格及最终覆盖结论。
// 步骤：核对时间及足底 → 限定可扫描区域 → 逐格确认正面积接触 → 拒绝缺证的单一支撑结论。
inline void verify_support(const nlohmann::json& vitals) {
    const auto& support = vitals.at("support");
    const auto& state = support.at("state");
    const auto& motion = vitals.at("motion");
    if (support.size() == 1 && (state == "unknown" || (state == "off_ground" &&
        motion.at("state") == "sampled" && motion.at("onGround") == false))) return;
    if (support.size() != 7 || support.at("source") != "client.blockShapes" || motion.at("state") != "sampled" ||
        motion.at("onGround") != true || support.at("physicsAtMs") != motion.at("sampledAtMs") ||
        !support.at("unknownCells").is_number_unsigned() || support.at("unknownCells") > 18)
        throw std::invalid_argument("MC: invalid support source");
    constexpr double tolerance = 1e-7;
    const auto& feet = support.at("feet");
    if (!support.at("halfWidth").is_number() || !feet.is_object() || feet.size() != 3 ||
        !std::ranges::all_of(feet,[](const auto& n) { return n.is_number(); })) throw std::invalid_argument("MC: invalid support coordinates");
    const auto half = support.at("halfWidth").get<double>();
    const auto x = feet.at("x").get<double>(), y = feet.at("y").get<double>(), z = feet.at("z").get<double>();
    if (!(half > 0 && half <= 0.5 && std::abs(x) < 29999999 && std::abs(y) < 29999999 && std::abs(z) < 29999999))
        throw std::invalid_argument("MC: invalid support footprint");
    const std::array low{std::floor(x-half-0.25),std::ceil(y-1.5-tolerance),std::floor(z-half-0.25)};
    const std::array high{std::floor(x+half+0.25),std::floor(y+tolerance),std::floor(z+half+0.25)};
    const auto count = (high[0]-low[0]+1)*(high[1]-low[1]+1)*(high[2]-low[2]+1);
    const auto unknown = support.at("unknownCells").get<unsigned>();
    const auto& contacts = support.at("contacts");
    if (!contacts.is_array() || contacts.size()+unknown > count) throw std::invalid_argument("MC: invalid support coverage");
    std::set<std::array<int,3>> seen;
    for (const auto& face : contacts) {
        const auto& cell = face.at("cell");
        const auto& block = face.at("block").get_ref<const std::string&>();
        const auto& box = face.at("box");
        if (face.size() != 3 || cell.size() != 3 || !valid_action_cell(cell) || block.empty() ||
            item_name(block) != block || !box.is_array() || box.size() != 6 ||
            !std::ranges::all_of(box,[](const auto& n) { return n.is_number(); })) throw std::invalid_argument("MC: invalid support face");
        const std::array pos{cell.at("x").get<int>(),cell.at("y").get<int>(),cell.at("z").get<int>()};
        for (std::size_t axis = 0; axis < pos.size(); ++axis)
            if (pos[axis] < low[axis] || pos[axis] > high[axis] || box[axis] >= box[axis+3] ||
                box[axis] < -0.25 || box[axis+3] > (axis == 1 ? 1.5 : 1.25))
                throw std::invalid_argument("MC: invalid support shape or cell");
        if (!seen.insert(pos).second || x+half <= pos[0]+box[0].get<double>() || x-half >= pos[0]+box[3].get<double>() ||
            z+half <= pos[2]+box[2].get<double>() || z-half >= pos[2]+box[5].get<double>() ||
            std::abs(y-(pos[1]+box[4].get<double>())) > tolerance) throw std::invalid_argument("MC: footprint misses support face");
    }
    const auto expected = contacts.empty() ? "unconfirmed" : contacts.size() == 1 && !unknown ? "contact" : "candidates";
    if (state != expected) throw std::invalid_argument("MC: unsupported block contact conclusion");
}
}
