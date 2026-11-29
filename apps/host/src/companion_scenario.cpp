#include "companion.hpp"

namespace dfy::app {
// 从当前实例取得固定场景所需的收件、查看及可选执行入口。
// 步骤：核对必需能力 → 记录本轮可用的业务工具 → 启用场景收件。
void CompanionSession::listen_scenario(plugins::PluginInstance& instance) {
    const auto inbox = plugins::companion_route(instance, *catalog_, "player.inbox", false);
    const auto visit = plugins::companion_route(instance, *catalog_, "visit.inspect", true);
    if (!inbox || !visit) throw std::invalid_argument("companion: player route not available");
    survey_tool_ = plugins::companion_route(instance, *catalog_, "search.progress", false);
    control_tool_ = plugins::companion_route(instance, *catalog_, "control.release", true);
    ask_tool_ = plugins::companion_route(instance, *catalog_, "question.open", true);
    admit_tool_ = plugins::companion_route(instance, *catalog_, "collect.admit", true).value_or("");
    receipt_tool_ = plugins::companion_route(instance, *catalog_, "collect.receipt", false).value_or("");
    mine_tool_ = plugins::companion_route(instance, *catalog_, "collect.mine", true).value_or("");
    return_tool_ = plugins::companion_route(instance, *catalog_, "collect.return", true).value_or("");
    visit_tool_ = *visit;
    inbox_.enable(*inbox);
}

// 推进宿主持有的固定场景，采掘依赖交付回执，新委托等待原回合退出。
// 步骤：同步世界与玩家信箱 → 推进询问、交付及采掘 → 结算原会话 → 接纳下一项。
void CompanionSession::advance_scenario() {
    sync_binding();
    review_exploration();
    inbox_.advance(*catalog_, clock_);
    if (!stopping_ && inbox_.status().control) request_stop();
    questions_.advance();
    delivery_.advance(questions_.grant(), address_, *catalog_, admit_tool_, receipt_tool_, clock_);
    mining_.advance(questions_.grant(), delivery_.status(), address_, *catalog_, mine_tool_, return_tool_, clock_);
    advance_conversation(inbox_.status().enabled);

    if (!stopping_ && !queued_ && !delivering_ && !conversation_.busy() && !questions_.busy() && address_) accept_player();
    if (stopping_ || !queued_ || delivering_ || conversation_.busy()) return;
    try {
        if (visit_ && visit_->task == queued_->revision) start_visit();
        else submit(queued_->text);
        delivering_ = std::move(queued_);
    } catch (const std::exception&) {
        if (visit_ && visit_->task == queued_->revision) visit_->phase = VisitPhase::failed;
        finish_message(*queued_, nullptr);
    }
    queued_.reset();
}
}
