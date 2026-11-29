#pragma once
#include "partner_skills.hpp"
#include <array>
#include <cmath>
#include <stdexcept>

namespace dfy::mc {
// 核实同一工作和出生的床位窗口、计数与最近一份实例，危险和可否入睡保持未确认。
// 步骤：绑定原环境与固定范围 → 校验加载覆盖 → 核对成床两半方位 → 约束缺失的床格及原因。
inline void verify_rest(const nlohmann::json& rest, const nlohmann::json& environment) {
    using Json = nlohmann::json;
    const auto& center = rest.at("center");
    if (rest.size() != 14 || rest.at("observation") != environment.at("id") || rest.at("dimension") != environment.at("dimension") ||
        rest.at("generation") != environment.at("generation") || rest.at("source") != "client.blockStates" || rest.at("danger") != "unknown" ||
        center.size() != 3 || !valid_action_cell(center) || rest.at("radius") != 4 || rest.at("vertical") != 2 || rest.at("cells") != 405)
        throw std::invalid_argument("MC: invalid bed survey scope");
    for (const auto key : {"unknownCells","complete","fragments"})
        if (!rest.at(key).is_number_unsigned() || rest.at(key) > 405) throw std::invalid_argument("MC: invalid bed count");
    const auto unknown = rest.at("unknownCells").get<int>(), complete = rest.at("complete").get<int>(), fragments = rest.at("fragments").get<int>();
    const auto& nearest = rest.at("nearest"), &fragment = rest.at("fragment");
    if (unknown+2*complete+fragments > 405 || nearest.is_null() != (complete == 0) || fragment.is_null() != (fragments == 0))
        throw std::invalid_argument("MC: inconsistent bed coverage");
    const auto in_range = [&](const Json& cell) {
        return cell.size() == 3 && valid_action_cell(cell) && std::ranges::all_of(std::array{"x","y","z"},[&](std::string_view axis) {
            return std::abs(cell.at(axis).get<int>()-center.at(axis).get<int>()) <= (axis == "y" ? 2:4);
        });
    };
    const auto bed = [](const Json& name) {
        constexpr std::array names{"white_bed","orange_bed","magenta_bed","light_blue_bed","yellow_bed","lime_bed","pink_bed","gray_bed",
            "light_gray_bed","cyan_bed","purple_bed","blue_bed","brown_bed","green_bed","red_bed","black_bed","bed"};
        return std::ranges::any_of(names,[&](auto item) { return name == item; });
    };
    const auto adjacent = [](Json cell, const Json& facing, int sign) {
        if (facing == "east" || facing == "west") cell["x"] = cell.at("x").get<int>()+(facing == "east" ? sign:-sign);
        else if (facing == "south" || facing == "north") cell["z"] = cell.at("z").get<int>()+(facing == "south" ? sign:-sign);
        else throw std::invalid_argument("MC: unknown bed facing");
        return cell;
    };
    if (complete) {
        if (nearest.size() != 6 || !bed(nearest.at("block")) || !in_range(nearest.at("foot")) || !in_range(nearest.at("head")) ||
            adjacent(nearest.at("foot"),nearest.at("facing"),1) != nearest.at("head")) throw std::invalid_argument("MC: unmatched bed pair");
        for (const auto key : {"footOccupied","headOccupied"})
            if (!nearest.at(key).is_boolean() && !nearest.at(key).is_null()) throw std::invalid_argument("MC: invalid bed occupied state");
    }
    if (fragments) {
        const auto& reason = fragment.at("reason"), &part = fragment.at("part"), &facing = fragment.at("facing"), &cell = fragment.at("cell");
        if (fragment.size() != 5 || !bed(fragment.at("block")) || !in_range(cell) || (!part.is_null() && part != "foot" && part != "head") ||
            (complete && (cell == nearest.at("head") || cell == nearest.at("foot")))) throw std::invalid_argument("MC: invalid partial bed");
        if (!facing.is_null()) static_cast<void>(adjacent(cell,facing,1));
        if (reason == "unreadable" && (part.is_null() || facing.is_null())) return;
        if (part.is_null() || facing.is_null() || (reason != "unloaded" && reason != "outside" && reason != "unpaired") ||
            (reason == "unloaded" && !unknown) || (reason == "outside") == in_range(adjacent(cell,facing,part == "foot" ? 1:-1)))
            throw std::invalid_argument("MC: invalid partial bed reason");
    }
}
}
