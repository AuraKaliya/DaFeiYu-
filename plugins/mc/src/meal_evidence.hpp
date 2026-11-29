#pragma once
#include "partner_effect.hpp"
#include "game_mode.hpp"
#include <stdexcept>

namespace dfy::mc {
// 检查一次进食提交的原话、手槽、总库存与饥饿回执；部分证据不构成已吃成。
// 步骤：绑定原话及提交 → 核对服端采样顺序 → 重算三项实效 → 区分在途、未确认和实退。
inline void verify_meal(const nlohmann::json& meal, const nlohmann::json& order, bool exited, const nlohmann::json& result) {
    const auto range = [](const auto& n, unsigned min, unsigned max) { return n.is_number_unsigned() && n >= min && n <= max; };
    const auto& before = meal.at("before");
    const auto& hand = meal.at("handAfter"), &stock = meal.at("stockAfter"), &food = meal.at("foodAfter");
    if (!meal.at("sourceMessage").is_number_unsigned() || meal.at("sourceMessage") != order || !meal.at("attempted").is_boolean() ||
        !meal.at("useFinished").is_boolean() || !meal.at("releaseRequested").is_boolean() ||
        !(hand.is_null() || range(hand,0,64)) || !(stock.is_null() || range(stock,0,2304)) || !(food.is_null() || range(food,0,20)))
        throw std::invalid_argument("MC: invalid meal observation");
    const bool attempted = meal.at("attempted").get<bool>(), finished = meal.at("useFinished").get<bool>();
    if (meal.contains("startMode")) verify_game_mode(meal.at("startMode"));
    if (!attempted) {
        const auto reason = result.value("reasonCode","");
        if ((reason == "bread_mode_unknown" && meal.at("startMode").at("value") != "unknown") ||
            (reason == "bread_requires_survival" && (meal.at("startMode").at("value") == "unknown" || meal.at("startMode").at("value") == "survival")))
            throw std::invalid_argument("MC: unsupported bread refusal for this mode");
        if (meal.at("state") != "not_attempted" || !before.is_null() || finished || meal.at("releaseRequested") != false ||
            !hand.is_null() || !stock.is_null() || !food.is_null() || meal.contains("endMode") || meal.contains("conflict") || meal.contains("submittedAtMs") || meal.contains("inventoryAtMs") ||
            meal.contains("foodAtMs") || meal.contains("useFinishedAtMs") || (exited && result.at("status") == "done"))
            throw std::invalid_argument("MC: meal effect before admission");
        return;
    }
    const auto& sent = meal.at("submittedAtMs");
    const auto& start_mode = meal.at("startMode");
    if (start_mode.at("value") != "survival" || start_mode.at("sampledAtMs") > sent ||
        (exited && !meal.contains("endMode")) || (meal.contains("endMode") && !same_survival_mode(start_mode,meal.at("endMode")) && !meal.contains("conflict")))
        throw std::invalid_argument("MC: meal lacks a confirmed survival mode window");
    if (meal.contains("original") || !sent.is_number_unsigned() || !game_uuid(before.at("actor")) ||
        !range(before.at("entityId"),0,INT32_MAX) || !range(before.at("slot"),36,44) || !range(before.at("hand"),1,64) ||
        !range(before.at("stock"),1,2304) || before.at("stock") < before.at("hand") || !range(before.at("food"),0,19) ||
        !before.at("foodSampledAtMs").is_number_unsigned() || !before.at("readAtMs").is_number_unsigned() ||
        before.at("foodSampledAtMs") > before.at("readAtMs") || before.at("readAtMs") > sent ||
        meal.contains("useFinishedAtMs") != finished || meal.contains("foodAtMs") != !food.is_null() ||
        ((!stock.is_null() || !hand.is_null()) && !meal.contains("inventoryAtMs")))
        throw std::invalid_argument("MC: invalid meal source or time");
    for (const auto key : {"inventoryAtMs","foodAtMs","useFinishedAtMs"})
        if (meal.contains(key) && (!meal.at(key).is_number_unsigned() || meal.at(key) < sent))
            throw std::invalid_argument("MC: meal packet predates use");
    if (meal.contains("conflict")) {
        const auto& conflict = meal.at("conflict");
        const auto& source = conflict.at("source");
        if (conflict.size() != 2 || (source != "held_item_changed" && source != "body_changed" && source != "inventory_changed" && source != "update_health") ||
            !conflict.at("sampledAtMs").is_number_unsigned() || conflict.at("sampledAtMs") < sent)
            throw std::invalid_argument("MC: invalid meal interference evidence");
    }
    const bool verified = !meal.contains("conflict") && finished && hand == before.at("hand").get<int>()-1 && stock == before.at("stock").get<int>()-1 &&
        food == std::min(20,before.at("food").get<int>()+5);
    const auto state = !exited ? "waiting" : verified ? "verified" :
        meal.contains("conflict") || finished || meal.contains("inventoryAtMs") || !food.is_null() ? "partial" : "unconfirmed";
    if (meal.at("state") != state || (exited && result.at("status") == "done" && !verified) ||
        (exited && result.at("status") == "blocked" && verified)) throw std::invalid_argument("MC: inconsistent meal confirmation");
}
}
