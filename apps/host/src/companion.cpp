#include "companion.hpp"
#include "run_log.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
constexpr auto state_refresh_interval = std::chrono::seconds(1);
// 要求实例自身提供经工具目录核验的角色声明。
plugins::CompanionOffer require_offer(plugins::PluginInstance& instance, const agent::ToolCatalog& catalog) {
    auto offer = plugins::companion_offer(instance, catalog);
    if (!offer) throw std::invalid_argument("companion: plugin offers no companion role");
    return std::move(*offer);
}
}

// 为原插件建立宿主拥有的独立上下文，构造失败自动撤销临时注册。
// 步骤：登记当前实例工具 → 验证可选角色声明 → 创建独立会话。
CompanionSession::CompanionSession(const std::shared_ptr<plugins::PluginInstance>& instance, const model::Config& config,
    const std::shared_ptr<events::BroadcastChannel>& channel, const model::Backend& backend, const agent::RunVersionLabels& labels,
    agent::ToolClock clock, plugins::PluginMailboxHost mailboxes, std::shared_ptr<RunLog> log)
    : mailboxes_(std::move(mailboxes)), log_(std::move(log)), instance_(instance), package_(instance->plugin_id()), catalog_(std::make_shared<agent::ToolCatalog>()),
      registration_(instance, catalog_), offer_(require_offer(*instance, *catalog_)),
      session_(config,channel,backend,4,log_ ? log_->sinks("companion") : agent::RunCaptureSinks{}),
      conversation_(session_, labels), clock_(std::move(clock)) {}

// 重新核对原代次与活动状态，弱引用不阻止空闲 DLL 卸载。
bool CompanionSession::bound() const noexcept {
    const auto instance = instance_.lock();
    return instance && instance->generation() == offer_.generation && instance->phase() == plugins::InstancePhase::active;
}

// 按插件声明的只读入口向游戏中的同一角色委托一个回合。
// 步骤：核对会话与来源 → 固定本轮工具和时钟 → 接纳后清理上一回执。
agent::TurnDiagnostics CompanionSession::submit(const std::string& prompt) {
    if (stopping_ || !bound()) throw std::logic_error("companion: binding unavailable");
    agent::RunOptions options;
    options.now = clock_;
    options.tools = catalog_->snapshot(std::span(&offer_.state_tool, 1), false);
    const auto admitted = conversation_.submit(prompt, std::move(options));
    result_.reset();
    return admitted;
}

// 推进正式伙伴信箱；单独打开的只读会话按原地址接纳用户委托。
// 步骤：核对实例和状态 → 投递插件信箱或只读委托 → 收取实际回合结果。
void CompanionSession::advance() {
    if (!stopping_ && !bound()) close();
    reader_.advance();
    if (partner_) {
        advance_partner();
        flush_partner_message();
    } else {
        sync_binding();
    }
    advance_conversation(partner_.has_value());
    if (!partner_ && !stopping_ && queued_ && !delivering_ && !conversation_.busy()) {
        try { submit(queued_->text); delivering_ = std::move(queued_); }
        catch (const std::exception&) { finish_message(*queued_,nullptr); }
        queued_.reset();
    }
}

// 对仍存活的角色发起下一次读回，并结算宿主之前接纳的委托。
// 步骤：按监听状态刷新 → 推进原会话 → 向原消息回报。
void CompanionSession::advance_conversation(bool auto_refresh) {
    if (!stopping_ && auto_refresh && !reader_.state().pending && clock_() >= next_refresh_) {
        refresh();
        next_refresh_ = clock_() + state_refresh_interval;
    }
    if (auto completed = conversation_.advance()) result_ = std::move(completed);
    if (result_ && delivering_) {
        finish_message(*delivering_, &*result_);
        delivering_.reset();
    }
}

// 先撤销新工具接纳，再关闭会话并保留实际退出责任。
// 步骤：关闭宿主普通接纳 → 向原插件请求停止 → 保存接纳状态以便被拒后重试。
void CompanionSession::close() {
    if (!stopping_) {
        stopping_ = true;
        registration_.revoke();
        reader_.revoke();
        if (!partner_) sync_binding();
        conversation_.close();
    }
    if (partner_ && !partner_->stop_accepted && !partner_->closed && bound()) {
        switch_partner(*instance_.lock(),false);
        partner_->stop_accepted = true;
    }
}

// 关闭原会话；可执行伙伴的实际退出由插件报告，单独的只读会话没有游戏接管依据。
void CompanionSession::request_stop() {
    if (!partner_ && !stopping_) {
        const auto& last = reader_.state().last;
        control_ = ControlReceipt{last ? last->generation : std::string{},0,ControlPhase::unconfirmed};
    }
    close();
}

// 从实际注册中重新取得只读范围，不能向被替换的实例读取。
std::uint64_t CompanionSession::refresh() {
    if (stopping_ || !bound()) throw std::logic_error("companion: binding unavailable");
    const auto& tool = offer_.state_tool;
    return reader_.refresh(catalog_->snapshot(std::span(&tool, 1), false), clock_);
}

// 换世界、断线及撤销时封闭旧信箱，迟到结果仍可归还原运行资源。
// 步骤：核对最后观察 → 撤销原地址和待投递责任 → 为当前真实来源签发新代次。
void CompanionSession::sync_binding() {
    const auto& observation = reader_.state();
    const bool live = !stopping_ && observation.link == CompanionLink::available && observation.last.has_value();
    if (live && address_ && address_->world == observation.last->generation && actor_ == observation.last->actor) return;
    if (address_) {
        messages_.bind(std::nullopt);
        address_.reset();
        queued_.reset();
        if (delivering_) conversation_.cancel();
        delivering_.reset();
    }
    if (live) {
        CompanionAddress fresh{id(), offer_.generation, observation.last->generation, runtime::next_domain()};
        actor_ = observation.last->actor;
        messages_.bind(fresh);
        address_ = std::move(fresh);
    }
}

// 仅开启原插件登记的伙伴循环，失败时保留其实际退出责任。
void CompanionSession::listen() {
    if (stopping_ || !bound()) throw std::logic_error("companion: inactive player source");
    listen_partner(*instance_.lock());
}

// 保留一条待处理的主侧消息，原命令重试不重复启动模型。
// 步骤：校验身份和待处理容量 → 登记原意图 → 把新消息移交宿主推进。
std::uint64_t CompanionSession::send(const CompanionAddress& address, CompanionMessageKind kind, std::uint64_t command,
    std::uint64_t reply_to, const std::string& text) {
    if (stopping_ || !bound() || !address_ || address != *address_) throw std::invalid_argument("companion: stale address");
    const bool fresh = command == messages_.next(CompanionSide::primary);
    if (partner_ && fresh) {
        if (kind != CompanionMessageKind::delegation && kind != CompanionMessageKind::inquiry)
            throw std::invalid_argument("companion: expected delegation or inquiry");
        if (!partner_->input.ready || partner_->input.departed || text.size() > 2048)
            throw std::invalid_argument("companion: paired player or bounded message required");
        if (kind == CompanionMessageKind::delegation && partner_->delegation)
            throw std::logic_error("companion: original delegation is still pending");
    }
    if (fresh && (queued_ || (delivering_ && kind == CompanionMessageKind::delegation)))
        throw std::logic_error("companion: message delivery pending");
    auto message = messages_.post(address, CompanionSide::primary, kind, command, reply_to, text);
    const auto revision = message.revision;
    if (fresh) queued_.emplace(std::move(message));
    return revision;
}

// 只把当前地址的输出关联到原任务或原询问，异常回执独立标记。
void CompanionSession::finish_message(const CompanionMessage& original, const CompletedTurn* turn) {
    if (!address_ || original.address != *address_) return;
    const bool success = turn && turn->status.result == runtime::OperationState::succeeded &&
        !turn->error && !turn->answer.empty() && turn->answer.size() <= 4096;
    const auto kind = original.kind == CompanionMessageKind::inquiry ? CompanionMessageKind::answer : CompanionMessageKind::report;
    messages_.post(*address_, CompanionSide::game, success ? kind : CompanionMessageKind::failed,
        messages_.next(CompanionSide::game), original.revision, success ? turn->answer : "子会话未能交付本次答复");
}

// 获取可跨界面复制的最新回合状态。
CompanionStatus CompanionSession::status() const {
    return {id(), offer_.generation, package_, offer_.state_topic, stopping_, closed(), conversation_.status(), control_, partner_ ? partner_->settled : 0};
}

// 仅返回仍与原回合匹配的可信结算结果。
std::optional<CompletedTurn> CompanionSession::result(std::uint64_t turn) const {
    if (result_ && result_->status.turn == turn) return result_;
    return {};
}

// 保留原观察与本次读取依据，玩家问位置不占用游戏动作或模型回合。
// 步骤：结合实际行动判断时效 → 复用近期观察或请求重读 → 标明最后确认与请求身份。
LocationAnswer CompanionSession::locate(LocationPurpose purpose) {
    const auto& state = reader_.state();
    LocationAnswer answer{location_basis(state, purpose, false, clock_(), state_refresh_interval), state.last, 0};
    if (stopping_ || !bound()) answer.basis = LocationBasis::disconnected;
    else if (answer.basis != LocationBasis::recent) answer.refresh = refresh();
    return answer;
}
}
