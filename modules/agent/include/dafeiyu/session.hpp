#pragma once
#include <dafeiyu/async_model.hpp>
#include <dafeiyu/hooks.hpp>
#include <dafeiyu/run_identity.hpp>
#include <dafeiyu/run_context.hpp>
#include <dafeiyu/tool_batch.hpp>
#include <dafeiyu/run_options.hpp>
#include <dafeiyu/run_journal.hpp>
#include <dafeiyu/plan_book.hpp>
#include <dafeiyu/plan_feedback.hpp>
#include <dafeiyu/observation_rebind.hpp>
#include <array>
#include <functional>

namespace dfy::agent {
class Session;
class RunLoop;
struct RunLoopState;
struct TurnNotifications { std::optional<events::ObservationReceipt> started, finished; };
enum class TurnFailure { none, model, history_commit, model_response, control, tool_execution, model_request };
// 固定大小的回合快照；状态来自原操作，接纳时刻可以晚于后台调用开始。
struct TurnDiagnostics {
    using TimePoint = model::CallDiagnostics::TimePoint;
    runtime::DomainId session = 0;
    std::uint64_t turn = 0;
    TimePoint accepted;
    TimePoint origin;
    std::optional<TimePoint> cancel_requested, settled, exited;
    runtime::OperationState result = runtime::OperationState::pending, exit = runtime::OperationState::pending;
    runtime::CancelReason cancellation = runtime::CancelReason::none;
    TurnFailure failure = TurnFailure::none;
    model::CallDiagnostics model;
    runtime::OperationState model_result = runtime::OperationState::pending, model_exit = runtime::OperationState::pending;
    TurnNotifications notifications;
    AttemptId attempt;
    std::size_t model_requests = 0, tool_requests = 0;
    std::size_t confirmation_requests = 0, waiting_confirmations = 0;
    PolicyReason stop_reason = PolicyReason::none;
    RunOrigin source = RunOrigin::user_request;
    std::uint64_t goal_revision = 0;
};
enum class RunFactKind { accepted, cancel_requested, model_finished, settled, exited };
// 已发生的生命周期事实；修订号反映宿主观察顺序，后台时间不必与修订顺序一致。
struct RunFact {
    std::uint64_t revision = 0;
    RunFactKind kind = RunFactKind::accepted;
    TurnDiagnostics::TimePoint observed;
    runtime::OperationState result = runtime::OperationState::pending;
    runtime::CancelReason cancellation = runtime::CancelReason::none;
    model::CallOutcome model = model::CallOutcome::pending;
    TurnFailure failure = TurnFailure::none;
    AttemptId attempt;
    runtime::DomainId model_request = 0;
};
struct ModelStepSnapshot {
    AttemptId attempt;
    model::CallDiagnostics call;
    runtime::OperationState result = runtime::OperationState::pending, exit = runtime::OperationState::pending;
    std::optional<model::Usage> usage;
    TurnDiagnostics::TimePoint observed_exit;
    std::size_t proposed_tools = 0;
};
// 模型前控制检查时固定的目标、计划与行动观察关联，无正文或可执行凭证。
struct ModelContextSnapshot {
    AttemptId attempt;
    std::uint64_t goal_revision = 0, plan_revision = 0;
    ModelPurpose purpose = ModelPurpose::direct;
    std::string plan_step;
    runtime::DomainId observation_binding = 0;
    // 无行动观察绑定时为未知，不把默认允许解释为采样已经核验。
    std::optional<bool> observations_current;
};
// 仅供可信验证入口读取的步骤模型文本；不是完成证据，普通诊断不得自动导出正文。
struct PlanStepOutput {
    PlanStepKey key;
    AttemptId last_attempt;
    std::string text;
};
// 固定运行生命周期快照；model_finished 保留首个模型退出，全部步骤另由专用查询返回。
struct RunSnapshot {
    TurnDiagnostics diagnostics;
    std::array<RunFact,5> facts{};
    std::size_t fact_count = 0;
};
// 宿主线程内的一轮问答结果，业务终态、通知回执与后台退出分别保留。
class TurnRequest {
  public:
    // 禁止复制问答身份和完成权。
    TurnRequest(const TurnRequest&) = delete;
    // 禁止赋值或隐式移动已接受回合。
    TurnRequest& operator=(const TurnRequest&) = delete;
    // 返回本会话接受时固定的回合号。
    std::uint64_t turn() const noexcept { return run_id().sequence; }
    // 返回本轮接纳时固定的运行身份，与旧回合号共用一个来源。
    RunId run_id() const noexcept { return attempt_.step.run; }
    // 返回当前单次问答所属的第一步骤，不签发新身份或推进执行。
    StepId step_id() const noexcept { return attempt_.step; }
    // 返回当前单次模型尝试的身份，取消与实际退出不改变此值。
    AttemptId attempt_id() const noexcept { return attempt_; }
    // 返回问答业务状态，Succeeded 表示完整问答已提交历史。
    std::shared_ptr<const runtime::Operation> operation() const noexcept { return result_.operation(); }
    // 返回本轮后台资源已退出确认，取消业务不提前完成此操作。
    std::shared_ptr<const runtime::Operation> exit() const noexcept { return exit_.operation(); }
    // 请求取消当前回合，提交前由宿主推进裁定；已提交成功不回滚。
    runtime::CancelDisposition request_cancel(runtime::CancelReason reason);
    // 借用成功回答，失败重抛原错误；取消和尚未完成明确拒绝。
    const std::string& answer() const;
    // 返回观察接纳回执副本，观察失败不会改写业务结果。
    TurnNotifications notifications() const noexcept { return notifications_; }
    // 返回当前或已退出回合的诊断值副本，不保留模型请求、事件载荷或正文。
    TurnDiagnostics diagnostics() const noexcept;
    // 借用当前回合的有界补充原话与实际送模回执，限可信宿主线程使用。
    const std::vector<TurnInput>& inputs() const noexcept { return inputs_; }
    // 给显示端区分新收件、实际送模和未带入的终态。
    std::uint64_t input_revision() const noexcept { return input_revision_; }
    // 复制当前诊断与已发生事实，读取不推进执行且不依赖通知是否接纳。
    RunSnapshot snapshot() const noexcept;
    // 复制已实际退出的模型步骤，不返回后台请求或业务正文。
    std::vector<ModelStepSnapshot> model_steps() const { return model_steps_; }
    // 复制每个已接纳模型请求的原目标及计划关联，后续修订不覆盖旧调用。
    std::vector<ModelContextSnapshot> model_contexts() const { return model_contexts_; }
    // 复制各批次工具的状态与策略决定，不持有原生代码。
    std::vector<BatchToolSnapshot> tool_steps() const;
    // 按批次顺序向可信宿主同步借出工具提议及对应的真实回执。
    void visit_tool_evidence(const ToolCaptureSink& visitor) const;
    // 从已返回的原模型响应与执行器原件核对调用数量，可按一次响应读取。
    ToolCallCounts tool_counts(std::optional<AttemptId> response = {}) const noexcept;
    // 为可信验证入口复制已退出工具的原回执；普通追踪不导出正文，调用不读取模型解释。
    std::optional<ToolResult> tool_result(runtime::DomainId candidate) const;
    // 返回可信控制界面的确认记录和待审参数；普通诊断与通知不包含这些正文。
    std::vector<ConfirmationSnapshot> confirmations() const;
    // 返回无正文的有界增量；查询不推进运行，旧游标和投影故障由结果明确说明。
    TraceDelta trace_delta(std::uint64_t after = 0, std::size_t limit = 256) const { return journal_.read(after,limit); }
    // 复制确认元数据，普通追踪不通过完整确认接口读取业务参数。
    std::vector<ConfirmationSummary> confirmation_steps() const;
    // 返回运行接纳前固定的公开版本，缺失标签保持未知。
    TraceVersions trace_versions() const { return versions_; }
    // 复制接纳时的来源、对象及修订关联，不保留观察载荷或提供实例。
    std::vector<ObservationInputFact> observation_inputs() const { return observation_inputs_; }
    // 返回运行接纳时的行动观察绑定；后续更新另由原接纳回执表示。
    runtime::DomainId initial_observation_binding() const noexcept { return initial_observation_binding_; }
    // 复制已接纳观察替换的元数据，不保留载荷或提供新的动作许可。
    std::vector<ObservationRebindReceipt> observation_rebinds() const { return observation_rebinds_; }
    // 复制显式规划的候选及进度；无规划返回空值，查询不执行模型或推进步骤。
    std::optional<PlanSnapshot> plan() const;
    // 按原步骤完整版本复制已提交的文本及最后模型尝试；尚无输出返回空值，不驱动工作。
    std::optional<PlanStepOutput> plan_output(const PlanStepKey& key) const;
    // 复制目标更新前已经停止的原计划，保留原结果与验证证据，不提供恢复执行入口。
    std::vector<PlanSnapshot> plan_history() const;
    // 复制反馈请求的无正文摘要，保留未满足及未知，不重新进行判定。
    std::vector<PlanFeedbackSnapshot> plan_feedback() const { return plan_feedback_; }
  private:
    friend class Session;
    friend class RunLoop;
    friend struct RunLoopState;
    // 冻结本步可知的三个统计范围，沿原步骤和尝试号关联上一份响应。
    DecisionStatusSource tool_count_status(ToolCallCounts previous, std::uint64_t step) const;
    // 已安装计划按稳定步骤 ID 提供待办、等待和验证证据，当前顺序步骤在尾注显式展示。
    std::optional<DecisionStatusSource> plan_status(std::uint64_t step, std::int64_t utc) const;
    // 为尚未发布的回合固定第一步骤与第一次尝试，不调用模型或观察者。
    explicit TurnRequest(RunId run, std::size_t trace_capacity) : attempt_{{run,1},1},journal_(run,trace_capacity) {}
    AttemptId attempt_;
    RunJournal journal_;
    // 一次结算从上次水位起等待的消息，旧回执保持原步骤及结果。
    void settle_inputs(InputState state, std::uint64_t step = 0) noexcept;
    std::vector<TurnInput> inputs_;
    std::size_t settled_inputs_ = 0;
    std::uint64_t input_revision_ = 0;
    TraceVersions versions_;
    std::vector<ObservationInputFact> observation_inputs_;
    runtime::DomainId initial_observation_binding_ = 0;
    RunOrigin source_ = RunOrigin::user_request;
    std::uint64_t goal_revision_ = 0;
    // 在完整上下文提交后记录消息数量及提交修订，不复制业务正文。
    void record_history() noexcept;
    std::uint64_t history_revision_ = 0;
    // 首次写入指定事实并签发修订号，固定槽位预留确保收尾无需分配。
    void record_fact(RunFactKind kind) noexcept;
    std::array<RunFact,5> facts_{};
    std::size_t fact_count_ = 0;
    runtime::OperationSource result_{true}, exit_;
    std::string answer_;
    std::exception_ptr error_;
    TurnNotifications notifications_;
    std::shared_ptr<model::ModelRequest> model_;
    std::unique_ptr<RunContext> context_;
    std::unique_ptr<ToolExecutor> tools_;
    std::unique_ptr<ConfirmationBook> confirmations_;
    std::unique_ptr<PlanBook> plan_;
    std::optional<ConfirmationCaller> plan_caller_;
    std::vector<PlanStepOutput> plan_outputs_;
    struct PlanRevisionRecord { PlanBinding expected; std::string guidance; };
    std::vector<PlanRevisionRecord> plan_revisions_;
    struct GoalRevisionRecord { PlanBinding expected; std::string goal; };
    std::vector<GoalRevisionRecord> goal_revisions_;
    std::vector<std::unique_ptr<PlanBook>> previous_plans_;
    std::size_t feedback_requests_ = 0;
    std::vector<PlanFeedbackSnapshot> plan_feedback_;
    std::size_t observation_rebind_requests_ = 0;
    std::vector<ObservationRebindReceipt> observation_rebinds_;
    std::vector<std::unique_ptr<ToolBatch>> batches_;
    std::vector<ModelStepSnapshot> model_steps_;
    std::vector<ModelContextSnapshot> model_contexts_;
    std::size_t model_requests_ = 0, tool_requests_ = 0;
    PolicyReason stop_reason_ = PolicyReason::none;
    model::CallDiagnostics completed_call_;
    runtime::OperationState completed_model_result_ = runtime::OperationState::pending, completed_model_exit_ = runtime::OperationState::pending;
    TurnDiagnostics::TimePoint accepted_;
    TurnDiagnostics::TimePoint origin_;
    std::optional<TurnDiagnostics::TimePoint> cancel_requested_, settled_, exited_;
    TurnFailure failure_ = TurnFailure::none;
};

// 单活跃运行的异步会话，工具和规划均由宿主显式开启；不包含磁盘持久化。
class Session {
  public:
    // 固定结果槽、共享事件通道与模型调用，历史正文总量最多 1 MiB。
    Session(model::Config config, std::shared_ptr<events::BroadcastChannel> events,
        std::size_t result_capacity = 4, model::Completion completion = {});
    // 使用显式结构化模型后端，复用同一会话、历史和结果生命周期。
    Session(model::Config config, std::shared_ptr<events::BroadcastChannel> events,
        model::Backend backend, std::size_t result_capacity = 4, RunCaptureSinks capture = {});
    // 取消并等待仍在使用会话输入的模型调用退出，外部回合结果继续有效。
    ~Session();
    // 禁止复制会话身份、历史及后台责任。
    Session(const Session&) = delete;
    // 禁止赋值或隐式移动进行中的会话。
    Session& operator=(const Session&) = delete;
    // 空闲时接受一轮问答，完整准备和模型提交成功后才发布开始通知。
    std::shared_ptr<TurnRequest> begin(const std::string& prompt);
    // 用明确的工具范围、策略和限额接纳一次运行，旧入口保持无工具行为。
    std::shared_ptr<TurnRequest> begin(const std::string& prompt, RunOptions options);
    // 仅在原回合接受补充时同步执行登记前回调，已封闭或满额时不调用。
    InputReceipt append_input(RunId expected, std::string text, std::optional<std::int64_t> event_utc_ms = {},
        std::uint64_t source_message = 0, const std::function<void()>& before_register = {});
    // 使用宿主绑定凭证处理确认命令，不在提交决定时执行动作；保留结果期间可重取原回执。
    ConfirmationReceipt decide(const ConfirmationCaller& caller, const ConfirmationCommand& command);
    // 由宿主绑定的验证入口确认步骤完成条件；重复同证据不重复推进，调用本身不执行后续工作。
    void confirm_plan_step(const ConfirmationCaller& caller, const PlanStepKey& key, std::string_view evidence);
    // 在步骤边界请求有限尾部重规划；返回待生成版本，重复原请求不再次调用模型。
    PlanBinding replan(const ConfirmationCaller& caller, PlanBinding expected, std::string_view guidance = {});
    // 在原工作已退出的步骤边界更新用户目标；返回新目标待生成版本，保持原权限及总预算。
    PlanBinding revise_goal(const ConfirmationCaller& caller, PlanBinding expected, std::string_view goal);
    // 在原步骤或明确的原工具退出后固定反馈基线和宿主条件，每个运行最多签发 64 次。
    PlanFeedbackTicket request_plan_feedback(const ConfirmationCaller& caller, const PlanStepKey& key,
        ObservationGuard baseline, std::string field, runtime::Value expected, runtime::DomainId completed_tool = 0);
    // 只有新采样明确满足原条件才确认原步骤；不满足或未知继续有界等待，不执行工具。
    ObservationAssessment verify_plan_feedback(const ConfirmationCaller& caller, const PlanFeedbackTicket& ticket, const ObservationGuard& current);
    // 在原步骤成功且实际退出后请求完整新观察，待验证步骤保持暂停。
    ObservationRebindTicket request_observation_rebind(const ConfirmationCaller& caller, const PlanStepKey& key);
    // 提交原刷新请求的新观察；命令不执行工具或模型，重复提交只重取原回执。
    ObservationRebindReceipt rebind_observations(const ConfirmationCaller& caller, const ObservationRebindTicket& ticket, const ActionObservations& next);
    // 推进一个有界阶段并采纳完整上下文，业务终态后仍等待实际退出；通知仅入队。
    void advance();
    // 空闲时清空已提交历史并通知，保持会话身份及回合号。
    events::ObservationReceipt clear();
    // 停止新回合并请求取消，等待实际退出期间仍可推进事件和管理操作。
    void close();
    // 返回是否有尚未实际退出的回合。
    bool busy() const noexcept { return static_cast<bool>(active_); }
    // 查询是否仍接纳新运行，关闭期间可能尚有在途工作。
    bool accepting() const noexcept { return *accepting_; }
    // 判断已经停止接纳且后台调用真正退出。
    bool closed() const noexcept { return !*accepting_ && !active_; }
    // 返回宿主签发的独立会话身份。
    runtime::DomainId id() const noexcept { return id_; }
    // 返回已提交消息数；文本失败保留原历史，工具事实可在最终回答前独立提交。
    std::size_t message_count() const noexcept { return history_->size(); }
    // 返回当前会话历史的读取代次，清空和更换基线后重新签发。
    std::uint64_t evidence_epoch() const noexcept { return evidence_epoch_; }
    // 按当前会话、代次及一基消息位置读取已提交的原始证据，拒绝跨绑定读取。
    MessageHistory read_evidence(std::uint64_t epoch, std::size_t first, std::size_t count) const;
    // 只读查询本会话当前绑定的旧版状态，清空或换绑后拒绝旧权限。
    std::string read_status(std::uint64_t epoch, std::string_view snapshot) const;
    // 返回失去局部协调器但仍在真实收尾的运行数量。
    static std::size_t retained() noexcept;
    // 在原宿主线程重试保留运行，实际退出前不释放工作责任。
    static std::size_t retry_retained();
  private:
    // 构造不可变会话事实并返回独立接纳回执，任何观察失败都留在通知边界。
    events::ObservationReceipt notify(std::string_view kind, std::uint64_t turn) noexcept;
    // 回收无客户端持有的已退出回合，保留结果继续计入槽容量。
    void collect() noexcept;
    model::Config config_;
    std::shared_ptr<events::BroadcastChannel> events_;
    std::shared_ptr<const runtime::StructDescriptor> descriptor_;
    const runtime::DomainId id_;
    std::uint64_t evidence_epoch_ = runtime::next_domain();
    std::uint64_t turn_ = 0;
    std::vector<std::shared_ptr<TurnRequest>> records_;
    std::unique_ptr<RunLoop> active_;
    std::shared_ptr<const MessageHistory> history_ = std::make_shared<const MessageHistory>();
    std::shared_ptr<const ContextStatus> status_, active_status_;
    std::shared_ptr<DecisionStatusStore> decision_store_;
    ToolCallCounts previous_tool_counts_;
    std::string status_binding_;
    std::uint64_t status_epoch_ = 0;
    const model::Backend backend_;
    const RunCaptureSinks capture_;
    std::shared_ptr<bool> accepting_ = std::make_shared<bool>(true);
    bool working_ = false;
};
}
