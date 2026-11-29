#include "companion.hpp"
#include <algorithm>
namespace dfy::app {
// 将同一任务的真实消息投影为可回查的计划板，旧世界记录保留其原绑定。
CompanionBoard CompanionSession::board(std::optional<std::uint64_t> task, std::uint64_t after) const {
    CompanionBoard result{id(), {}, 0, false, false, messages_.since(after)};
    result.partner = partner_.has_value();
    const auto history = messages_.since(0);
    // 自然事件按原事实修订回看；记录玩家开口本身不建立委托。
    const auto group = [](const CompanionMessage& msg) { return msg.task ? msg.task : msg.reply_to ? msg.reply_to : msg.revision; };
    for (const auto& msg : history.messages) {
        const auto id = group(msg);
        if (std::find(result.tasks.begin(), result.tasks.end(), id) == result.tasks.end()) result.tasks.push_back(id);
        if (!task || *task == id) result.binding_current = address_ == msg.address && bound();
    }
    if (task) std::erase_if(result.messages.messages, [&](const auto& msg) { return group(msg) != *task; });
    result.historical = task && !result.tasks.empty() && *task != result.tasks.back();
    result.discarded_through = history.gap ? history.oldest - 1 : 0;
    return result;
}
}
