#include "host.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
namespace dfy::app {
constexpr auto state_refresh_interval = std::chrono::seconds(1);
// 复用正式应用的实例管理和固定传输，场景回合通过同一 Agent Session 和实际 ToolExecutor 执行。
ScenarioHost::ScenarioHost(const model::Config& config, const std::filesystem::path& packages,
    const std::filesystem::path& user, const model::Backend& backend, ApplicationRunConfig run)
    : Application(config, packages, user, backend, run),
      session_(config, std::make_shared<events::BroadcastChannel>(std::make_shared<events::EventStore>(256,64),16,8), backend),
      clock_(std::move(run.tool_clock)) {}
// 只接纳活动角色声明，为场景建立独立、可撤销的真实注册。
runtime::DomainId ScenarioHost::open_companion(const std::string& package) {
    const auto instance = plugins().instance(package);
    if (registration_) {
        if (bound() && package_ == package) return id();
        throw std::logic_error("scenario: already bound");
    }
    auto registration = std::make_unique<plugins::PluginTools>(instance,catalog_);
    auto offer = plugins::companion_offer(*instance,*catalog_);
    if (!offer) throw std::invalid_argument("scenario: no companion offer");
    registration_ = std::move(registration);
    instance_ = instance;
    offer_ = std::move(*offer);
    package_ = package;
    return id();
}
// 校验当前测试会话身份。
void ScenarioHost::check(runtime::DomainId expected) const {
    if (!registration_ || expected != id()) throw std::invalid_argument("scenario: stale session");
}
// 重新核对原代次与活动状态，弱引用不阻止空闲 DLL 卸载。
bool ScenarioHost::bound() const {
    const auto instance = instance_.lock();
    return instance && instance->generation() == offer_.generation && instance->phase() == plugins::InstancePhase::active;
}

// 从当前实例取得固定场景所需的收件、查看及可选执行入口。
// 步骤：核对必需能力 → 记录本轮可用的业务工具 → 启用场景收件。
void ScenarioHost::listen_companion(runtime::DomainId expected) {
    check(expected);
    if (!bound() || stopping_) throw std::invalid_argument("scenario: inactive session");
    auto& instance = *instance_.lock();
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

// 让正式插件运行并推进原场景工作，退出后才解释单次查看的实际证据。
// 步骤：推进插件和原控制 → 同步状态及玩家输入 → 结算真实工具 → 接纳下一次查看。
runtime::RunResult ScenarioHost::advance_plugins() {
    const auto advanced = Application::advance_plugins();
    if (!registration_) return advanced;
    advance_control();
    if (!stopping_ && !bound()) close();
    reader_.advance();
    sync_binding();
    review_exploration();
    inbox_.advance(*catalog_, clock_);
    if (!stopping_ && inbox_.status().control) request_stop();
    questions_.advance();
    delivery_.advance(questions_.grant(), address_, *catalog_, admit_tool_, receipt_tool_, clock_);
    mining_.advance(questions_.grant(), delivery_.status(), address_, *catalog_, mine_tool_, return_tool_, clock_);
    if (!stopping_ && inbox_.status().enabled && !reader_.state().pending && clock_() >= next_refresh_) {
        refresh();
        next_refresh_ = clock_() + state_refresh_interval;
    }
    session_.advance();
    if (visit_work_ && visit_work_->diagnostics().exit != runtime::OperationState::pending) {
        verify_visit(*visit_,*visit_work_,visit_tool_);
        visit_work_.reset();
        if (ask_tool_ && visit_->phase == VisitPhase::observed && address_ == visit_->address)
            questions_.open(*visit_,catalog_->snapshot(std::span(&*ask_tool_,1),true),clock_);
        if (address_ == visit_->address) {
            const bool observed = visit_->phase == VisitPhase::observed;
            const bool arrived = observed || visit_->phase == VisitPhase::arrived;
            const auto kind = arrived ? CompanionMessageKind::report : CompanionMessageKind::failed;
            const auto text = observed ? "已到达地标并发现目标" : arrived ? "已到达地标，暂未发现目标" : "查看未取得到达证据";
            messages_.post(*address_, CompanionSide::game, kind, messages_.next(CompanionSide::game), visit_->task, text);
        }
    }
    if (!stopping_ && !session_.busy() && !questions_.busy() && address_) {
        accept_player();
        if (visit_ && visit_->phase == VisitPhase::queued) {
            try { start_visit(); }
            catch (const std::exception&) {
                visit_->phase = VisitPhase::failed;
                messages_.post(*address_,CompanionSide::game,CompanionMessageKind::failed,
                    messages_.next(CompanionSide::game),visit_->task,"查看未取得到达证据");
            }
        }
    }
    return advanced;
}
// 停止新动作，但为已提交的控制和消费保留退出路径。
void ScenarioHost::close() {
    if (stopping_) return;
    stopping_ = true;
    registration_->revoke();
    reader_.revoke();
    questions_.withdraw();
    delivery_.close();
    mining_.close();
    sync_binding();
    session_.close();
}
// 当前世界与原生操作尚有在途工作时保持停止中。
std::optional<CompanionStatus> ScenarioHost::companion_status() const {
    if (!registration_) return {};
    const bool closed = stopping_ && session_.closed() && !reader_.state().pending && !inbox_.busy() &&
        !questions_.busy() && !delivery_.busy() && !mining_.busy() && !control_executor_;
    return CompanionStatus{id(),offer_.generation,package_,offer_.state_topic,stopping_,closed,{},control_,0};
}
// 原场景退出后才释放真实插件管理器。
plugins::ShutdownResult ScenarioHost::close_plugins() noexcept {
    if (registration_ && !companion_status()->closed) {
        try { request_stop(); }
        catch (...) { return plugins::ShutdownResult::failed; }
        if (!companion_status()->closed) return plugins::ShutdownResult::pending;
    }
    return Application::close_plugins();
}
// 只对原会话发出停止请求。
void ScenarioHost::stop_companion(runtime::DomainId expected) { check(expected); request_stop(); }
// 核对原会话后刷新世界读数。
std::uint64_t ScenarioHost::refresh_companion(runtime::DomainId expected) { check(expected); return refresh(); }
// 先为原绑定保留接管票据，再协作关闭所有普通工作；失败时保留未核实结论。
// 步骤：核对游戏回执或签发停止 → 提交独立票据 → 关闭普通接纳。
void ScenarioHost::request_stop() {
    if (stopping_) return;
    if (address_) {
        control_ = inbox_.status().control.value_or(ControlReceipt{address_->world});
        if (control_->phase == ControlPhase::requested) try {
            if (!control_tool_) throw std::logic_error("companion: no release route");
            const auto args = nlohmann::json{{"generation", address_->world}}.dump();
            auto scope = catalog_->snapshot(std::span(&*control_tool_, 1), true).bind_arguments(*control_tool_, args);
            const auto name = scope.definitions().at(0).name;
            const agent::RunId run{runtime::next_domain(), 1};
            auto executor = std::make_unique<agent::ToolExecutor>(run, std::move(scope), agent::ToolLimits{1, std::chrono::seconds(5)}, nullptr, clock_);
            control_work_ = executor->submit({{run, 1}, 1}, {"release", name, args});
            executor->advance();
            control_executor_ = std::move(executor);
        } catch (const std::exception&) { control_->phase = ControlPhase::unconfirmed; }
    } else {
        const auto& last = reader_.state().last;
        control_ = ControlReceipt{last ? last->generation : std::string{}, 0, ControlPhase::unconfirmed};
    }
    close();
}

// 只按游戏侧实际退出回执公布控制释放，失联或本地关闭均保留未核实。
// 步骤：等待原票据退出 → 核对世界及来源 → 记录结论并归还资源。
void ScenarioHost::advance_control() {
    if (!control_executor_) return;
    control_executor_->advance();
    if (control_work_->exit()->state() == runtime::OperationState::pending) return;
    const auto& outcome = control_work_->outcome();
    control_->phase = ControlPhase::unconfirmed;
    if (outcome.succeeded && control_work_->fault() == agent::ToolError::none && outcome.output.size() < 1024) {
        const auto data = nlohmann::json::parse(outcome.output, nullptr, false);
        if (data.is_object() && data.contains("generation") && data["generation"] == control_->world &&
            data.contains("phase") && data["phase"] == "released" && data.contains("order") && data["order"].is_number_unsigned() &&
            (!control_->order || control_->order == data["order"])) {
            control_->order = data.at("order").get<std::uint64_t>();
            control_->phase = ControlPhase::released;
        }
    }
    control_work_.reset();
    control_executor_.reset();
}

// 从实际注册中重新取得只读范围，不能向被替换的实例读取。
std::uint64_t ScenarioHost::refresh() {
    if (stopping_ || !bound()) throw std::logic_error("companion: binding unavailable");
    const auto& tool = survey_tool_ ? *survey_tool_ : offer_.state_tool;
    return reader_.refresh(catalog_->snapshot(std::span(&tool, 1), false), clock_);
}

// 换世界、断线及撤销时封闭旧信箱，迟到结果仍可归还原运行资源。
// 步骤：核对最后观察 → 撤销原地址和待投递责任 → 为当前真实来源签发新代次。
void ScenarioHost::sync_binding() {
    const auto& observation = reader_.state();
    const bool live = !stopping_ && observation.link == CompanionLink::available && observation.last.has_value();
    if (live && address_ && address_->world == observation.last->generation && actor_ == observation.last->actor) return;
    if (address_) {
        if (review_ && !review_->recovery) {
            review_->stage = ReviewStage::interrupted;
            review_->verification = "原世界绑定已失效，最后一次观察之后的进展未核实";
        }
        messages_.bind(std::nullopt);
        address_.reset();
        inbox_.bind(std::nullopt);
        questions_.withdraw();
        if (visit_work_) visit_work_->request_cancel(runtime::CancelReason::user);
        if (visit_ && visit_->phase == VisitPhase::queued) visit_->phase = VisitPhase::withdrawn;
    }
    if (live) {
        CompanionAddress fresh{id(), offer_.generation, observation.last->generation, runtime::next_domain()};
        actor_ = observation.last->actor;
        messages_.bind(fresh);
        inbox_.bind(fresh);
        address_ = std::move(fresh);
    }
}

// 按原玩家意图处理答复或建立查看委托，并保留被接替任务的计划板。
// 步骤：分派原问题答复 → 核对新查看的条件 → 接纳新任务并轮换历史。
void ScenarioHost::accept_player() {
    const auto entry = inbox_.take();
    if (!entry) return;
    if (!entry->declined_question.empty()) {
        questions_.decline(*address_, inbox_.status().owner, entry->sequence, entry->declined_question);
        return;
    }
    const auto& question = questions_.current();
    if (!entry->collection_question.empty()) {
        if (question && question->phase == QuestionPhase::waiting && question->owner == inbox_.status().owner &&
            question->address == *address_ && entry->sequence > question->after && std::to_string(question->id) == entry->collection_question &&
            !question->return_place.empty())
            questions_.authorize(*address_, question->owner, question->id, question->revision, AnswerEntry::game,
                entry->sequence, entry->quantity, entry->text);
        return;
    }
    const auto home = mining_.status().home.phase;
    const bool returned = home == ReturnPhase::delivered || home == ReturnPhase::shortfall ||
        (home == ReturnPhase::uncertain && !mining_.status().home.evidence.empty());
    if (entry->visit_place.empty() || (question && (question->phase == QuestionPhase::waiting ||
        (question->phase == QuestionPhase::authorized && !returned)))) return;
    CompanionVisit visit{*address_, entry->sequence, 0, inbox_.status().owner, entry->text, entry->visit_place};
    // 在新任务接纳前准备旧任务的值副本，接纳成功后才替换历史槽。
    std::optional<BoardTask> previous;
    if (visit_) {
        // 历史副本内存不足时仍接纳新委托，并在查询时标记缺口。
        try { previous = current_board_task(); }
        catch (const std::bad_alloc&) { previous.reset(); }
    }
    visit.task = messages_.post(*address_,CompanionSide::primary,CompanionMessageKind::delegation, messages_.next(CompanionSide::primary),0,entry->text).revision;
    if (previous) {
        auto& slot = past_visits_[next_past_];
        if (slot) discarded_through_ = std::max(discarded_through_, slot->visit.task);
        slot = std::move(previous);
        next_past_ = (next_past_ + 1) % past_visits_.size();
    } else if (visit_) discarded_through_ = visit_->task;
    visit_ = std::move(visit);
}

// 管理中心的结构化决定必须对应当前游戏与原玩家，参数来自受信用户入口。
CollectionGrant ScenarioHost::authorize_companion(const CompanionAddress& address, std::uint64_t question,
    std::uint64_t revision, std::uint64_t command, std::uint64_t quantity) {
    if (stopping_ || !bound() || !address_ || *address_ != address || !inbox_.status().ready)
        throw std::invalid_argument("companion: stale decision source");
    return questions_.authorize(address, inbox_.status().owner, question, revision, AnswerEntry::management,
        command, quantity, "采 " + std::to_string(quantity) + " 块带回来");
}

// 从原始玩家消息生成固定参数，允许模型仅调用一次已授权的查看工具。
// 步骤：核对原绑定 → 固定工具与原参数 → 提交独立回合并保留实际工作。
void ScenarioHost::start_visit() {
    if (!bound() || !address_ || visit_->address != *address_) throw std::logic_error("companion: expired visit");
    const auto args = visit_arguments(*visit_);
    agent::RunOptions options;
    options.now = clock_;
    options.tools = catalog_->snapshot(std::span(&visit_tool_, 1), true).bind_arguments(visit_tool_, args);
    options.policy.tool_limit = 1;
    const auto input = visit_->text + "\n宿主为原玩家委托固定的查看参数\n" + args;
    visit_work_ = session_.begin(input,std::move(options));
    visit_->run = visit_work_->run_id();
    visit_->phase = VisitPhase::submitted;
}

}
