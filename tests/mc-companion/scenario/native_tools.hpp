#pragma once

// 场景工具只随固定测试 DLL 编译；正式包中的应用工具扩展表为空。
namespace dfy::mc::native_tools {
// 序列化向原玩家提问的正式请求。
inline std::string ask_request(const NativeJob& job, std::string_view key) {
    return dfy::mc::question_request(job.id, key, job.arguments);
}

// 只按正式协议验证后的游戏回执登记向原玩家提问。
inline void ask_reply(NativeJob& job, std::string_view reply) {
    job.output = dfy::mc::question_reply(reply, job.id, job.arguments);
    job.effect = DFY_V2_TOOL_APPLIED;
}

// 序列化采集接纳的正式请求。
inline std::string admit_request(const NativeJob& job, std::string_view key) {
    return dfy::mc::delivery_request(true, job.id, key, job.arguments);
}

// 只按正式协议验证后的游戏回执登记采集接纳。
inline void admit_reply(NativeJob& job, std::string_view reply) {
    job.output = dfy::mc::delivery_reply(true, reply, job.id, job.arguments);
    if (job.output != "null") job.effect = DFY_V2_TOOL_APPLIED;
}

// 序列化原采集回执的正式请求。
inline std::string receipt_request(const NativeJob& job, std::string_view key) {
    return dfy::mc::delivery_request(false, job.id, key, job.arguments);
}

// 只按正式协议验证后的游戏回执登记原采集回执。
inline void receipt_reply(NativeJob& job, std::string_view reply) {
    job.output = dfy::mc::delivery_reply(false, reply, job.id, job.arguments);
}

// 序列化原探索进展的正式请求。
inline std::string survey_request(const NativeJob& job, std::string_view key) {
    return dfy::mc::survey_request(job.id, key, job.arguments);
}

// 只按正式协议验证后的游戏回执登记原探索进展。
inline void survey_reply(NativeJob& job, std::string_view reply) {
    job.output = dfy::mc::world_reply(reply, job.id, true);
}

constexpr std::array<NativeToolExtension, 7> entries{{
    {"inspect", "visit.inspect", "Visit the landmark identified by the player's original inspection order.",
     R"({"type":"object","properties":{"generation":{"type":"string"},"order":{"type":"integer"},"place":{"type":"string"}},"required":["generation","order","place"],"additionalProperties":false})",
     DFY_V2_TOOL_CHANGES_STATE, dfy::mc::GameAction::inspect},
    {"ask", "question.open", "Ask the bound player about the observed material.",
     R"({"type":"object","properties":{"generation":{"type":"string"},"order":{"type":"integer"},"question":{"type":"string"}},"required":["generation","order","question"],"additionalProperties":false})",
     DFY_V2_TOOL_CHANGES_STATE | DFY_V2_TOOL_IDEMPOTENT, {}, ask_request, ask_reply},
    {"admit", "collect.admit", "Admit the user's exact collection order.",
     R"({"type":"object","properties":{"generation":{"type":"string"},"question":{"type":"string"},"grant":{"type":"string"},"owner":{"type":"string"},"order":{"type":"integer"},"quantity":{"type":"integer"},"material":{"type":"string"},"returnPlace":{"type":"string"},"via":{"type":"string"},"command":{"type":"string"}},"required":["generation","question","grant","owner","order","quantity","material","returnPlace","via","command"],"additionalProperties":false})",
     DFY_V2_TOOL_CHANGES_STATE | DFY_V2_TOOL_IDEMPOTENT, {}, admit_request, admit_reply},
    {"receipt", "collect.receipt", "Read the original delivery receipt.",
     R"({"type":"object","properties":{"generation":{"type":"string"},"question":{"type":"string"},"grant":{"type":"string"},"owner":{"type":"string"},"order":{"type":"integer"},"quantity":{"type":"integer"},"material":{"type":"string"},"returnPlace":{"type":"string"},"via":{"type":"string"},"command":{"type":"string"}},"required":["generation","question","grant","owner","order","quantity","material","returnPlace","via","command"],"additionalProperties":false})",
     0, {}, receipt_request, receipt_reply},
    {"mine", "collect.mine", "Mine one block under the admitted material order.",
     R"({"type":"object","properties":{"generation":{"type":"string"},"question":{"type":"string"},"grant":{"type":"string"},"index":{"type":"integer"}},"required":["generation","question","grant","index"],"additionalProperties":false})",
     DFY_V2_TOOL_CHANGES_STATE, dfy::mc::GameAction::mine},
    {"return", "collect.return", "Return to the agreed meeting point and read the carried quantity.",
     R"({"type":"object","properties":{"generation":{"type":"string"},"question":{"type":"string"},"grant":{"type":"string"}},"required":["generation","question","grant"],"additionalProperties":false})",
     DFY_V2_TOOL_CHANGES_STATE, dfy::mc::GameAction::home},
    {"survey", "search.progress", "Read the current world and observed exploration coverage.",
     R"({"type":"object","properties":{"order":{"type":"integer"},"inquiry":{"type":"string"}},"additionalProperties":false})",
     0, {}, survey_request, survey_reply, true}
}};
}
