#pragma once
#include <dafeiyu/tool_abi_v2.h>
#include <nlohmann/json.hpp>
#include <string>

namespace dfy::mc {
struct TurnTrigger { std::string kind, event, id; };
struct ActionOrigin {
    TurnTrigger trigger;
    uint64_t session=0, turn=0, step=0, attempt=0, invocation=0;
};

// 按直接引发回合的输入归类，批次保留原首末事件；独立唤醒使用本次请求号。
// 步骤：识别实际收件或批次 → 区分外部回执与自主唤醒 → 保留原事件或此次唤醒的身份。
inline TurnTrigger turn_trigger(std::string_view wake, const nlohmann::json& facts, uint64_t request) {
    if (wake=="game.event" && !facts.empty()) {
        const auto first=std::to_string(facts.front().at("sequence").get<uint64_t>());
        if (facts.size()==1) return {"passive",facts.front().at("type").get<std::string>(),first};
        return {"passive","game.batch",first+":"+std::to_string(facts.back().at("sequence").get<uint64_t>())};
    }
    const bool incoming=wake=="main.delegation" || wake=="question.result" || wake=="approval.result" ||
        wake=="scene.changed" || wake=="follow.attention" || wake=="vitals.attention";
    return {incoming ? "passive" : "active",std::string(wake),"request."+std::to_string(request)};
}
}
