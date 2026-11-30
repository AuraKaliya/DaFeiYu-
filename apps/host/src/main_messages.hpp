#pragma once
#include "domain_delegation.hpp"
#include "chat_log.hpp"
#include "tone_memory.hpp"
#include <dafeiyu/run_identity.hpp>
#include <dafeiyu/mailboxes.hpp>
#include "conversation.hpp"
#include <map>
#include <deque>
#include <stdexcept>

namespace dfy::app {
class Application;
class SoftwareLog;
class RunLog;
class TaskReflection;
// 标识已确定不可能执行的撤回指令，队首遇到这种输入时可以继续处理后项。
class InvalidMemoryRevocation : public std::invalid_argument {
  public:
    using std::invalid_argument::invalid_argument;
    static constexpr std::string_view reason = "invalid_memory_reference";
};
// 固定原文与目的地，普通发送跨启动有效，追加与队列绑定原实例和回合。
nlohmann::json user_envelope(std::string_view route, const std::string& text, const std::string& instance,
    agent::RunId target, std::optional<std::int64_t> source_utc_ms = {});
// 业务线程持有投递责任，数据库先记录交付边界，再调用原应用入口。
class MainMessages : public std::enable_shared_from_this<MainMessages> {
  public:
    // 绑定独占目录的当前实例和原业务线程。
    MainMessages(Application& application, std::shared_ptr<MessageStore> store, std::string instance, SoftwareLog* log,
        RunLog* trace, bool structured, std::shared_ptr<TaskReflection> reflection, ToneRecallOptions tone_recall, bool recent_summary);
    // 释放本档案为持久信件开设的进程期通知地址。
    ~MainMessages();
    // 子会话寄信后唤醒送信泵。
    void letters_ready() noexcept { letters_due_=true; }
    // 用真实信箱传递一个稳定信件指针，正文始终由接收方受控读取。
    void advance_letters();
    // 为面向用户的回合固定发言工具与渠道说明，保留已有的专用工具范围。
    bool prepare_output(agent::RunOptions& options, DialogueAudience audience, const std::string& prompt);
    // 在本体推进线程轮转查证，完成后向原主人聊天投递一次。
    void advance_delegations();
    // 在每个主会话入口固定受众；主人私聊可按主题或稳定身份读取一份原件。
    void prepare_memory(agent::RunOptions& options, DialogueAudience audience, const std::string& prompt);
    // 绑定本体直接接纳的工具任务，子会话与信箱转述无此入口。
    void watch_task(const agent::TurnDiagnostics& run, const std::string& goal, const std::string& tool,
        runtime::DomainId provider, const agent::ToolSnapshot& scope, std::optional<std::string> expected = {},std::optional<ComparisonTag> comparison={},nlohmann::json reader=nullptr);
    // 在实际提交前验证已登记的比较条件。
    void validate_case(const ComparisonTag& tag) const {store_->validate_case(tag);}
    // 主人登记比较条件或根据已有原件事后指定检查点。
    void manage_case(const std::vector<std::string>& words);
    // 只在原运行实际退出后固化计划、工具动作与独立的验证回执。
    void task_exited(const agent::TurnRequest& run);
    // 前台工作及信箱优先，空闲推进最多整理一份仍获准的任务亲历。
    void review_idle_task(bool idle);
    // 收尾时等待空闲推断实际退出。
    bool close_reflection();
    // 管理终端查询可收录的最近原话身份。
    std::string last_memory_source() const { return store_->last_memory_source(); }
    // 核对当前管理连接实际使用的档案和数据库版本。
    nlohmann::json profile_info() const {return store_->profile_info();}
    // 报告本机语气编码器状态，不公开待编码来信。
    std::string_view tone_encoder_state() const {return tone_recall_.encoder_state ? tone_recall_.encoder_state() : "disabled";}
    // 仅管理入口可指定分身权限与一份明确共享的本人原话。
    void grant_avatar(const std::string& plugin,const std::string& channel,const std::string& account,int access,std::string_view source);
    // 主人通过管理命令审阅、发布、校正、撤下知识，或授权某版给指定子库。
    nlohmann::json manage_knowledge(const std::vector<std::string>& words);
    // 仅受信管理入口可收录或撤回当前档案原件的读取权。
    void change_memory(std::string_view identity, const std::optional<std::string>& topic, std::int64_t command_message = 0);
    // 明确清空会话后隔离旧回合的投影，旧投递仍按原号结算。
    void clear_context(std::uint64_t through) noexcept { context_floor_ = through; delivered_.reset(); }
    // 明确清空时同步撤下待恢复的近期摘要。
    void clear_recent_context();
    // 绑定业务线程的实时终端输出，只有首次写盘成功才通知。
    void on_reply(std::function<void(const std::string&)> sink) { reply_sink_ = std::move(sink); }
    // 查询原回合仍在等待写入的一项投递号，供发起终端等待或说明结果。
    std::string pending_reply(agent::RunId run) const;
    // 将已经入库且尚未投递的原文交付给其指定入口，保留独立的实际回执。
    nlohmann::json deliver(std::int64_t id, const nlohmann::json& envelope, std::int64_t stored_utc_ms);
    // 渠道已经持有原提交键时，直接沿用该原件交付。
    nlohmann::json deliver(const ChatOrigin& origin,const nlohmann::json& envelope,std::int64_t stored_utc_ms);
    // 在终端命令空间按原号入库，可绑定本轮明确选择的旧任务。
    void terminal(const std::string& submission, const std::string& text, std::string_view task_reference = {},bool check_live=false);
    // 重试已知结果的写盘，不重发已执行的动作。
    void flush();
    // 启动时区分未交付、可恢复队列和实效未知的旧运行。
    void restore();
    // 业务收尾时完成已核实结果的写盘，无法持久化则报告收尾失败。
    void finish();
    // 将存储失败限定为软件事件，正文及 SQL 不进入诊断。
    void storage_failed() const noexcept;
    // 在启动待发项前固定交付边界，返回渠道原件号；无持久记录时为零。
    std::uint64_t start_queue(std::uint64_t native);
    // 关联从队首开始的新回合与原始用户消息号。
    void started_queue(std::uint64_t native, agent::RunId run);
    // 在等待项离开队列前写入移除或无效原件的最终回执。
    void remove_queue(std::uint64_t native, bool invalid_memory_reference = false);
    // 根据原运行收件与唯一结算登记实际送模步骤和面向用户的回答。
    void observe(agent::RunId run, const std::vector<agent::TurnInput>& inputs, const CompletedTurn* completed);
  private:
    // 保存最新已核实的投递状态，暂时写盘失败时保留原消息号。
    void publish(const ChatOrigin& origin, const nlohmann::json& receipt);
    // 交付标记写盘成功后才进入业务，重试沿原提交合并连续故障。
    nlohmann::json dispatch(const ChatOrigin& origin,const nlohmann::json& envelope,std::int64_t stored_utc_ms,bool retrying);
    // 归还已经成功写入或被更新状态覆盖的待补回执。
    void receipt_saved(std::int64_t id,const nlohmann::json& receipt);
    // 将既有裁定写入消息库，失败时按原件重试。
    void save_receipt(const ChatOrigin& origin,const nlohmann::json& receipt);
    // 同文复用已有投递时沿用原写入状态及可核实的渠道消息号。
    void reused_reply(agent::RunId run,const nlohmann::json& receipt) const;
    // 校验一次显式发言，将实际写入状态交还原工具调用。
    std::unique_ptr<agent::ToolWork> speak(const agent::ToolInvocation& invocation);
    // 注册主人私聊中的记忆判断与按需检索契约。
    void register_memory_tools();
    // 注册对本轮实际收到的信件进行显式签收的私聊工具。
    void register_letter_tools();
    // 主 Agent 可按本轮看到的原件提议知识候选。
    void register_knowledge_tool();
    // 从原主档案信箱装配带发信者及内容类型的证据。
    agent::DecisionStatusSource letter_source(std::uint64_t turn,const nlohmann::json& selection) const;
    // 仅在主人私聊的实时状态中提示仍有待签收来信。
    std::optional<agent::DecisionStatusSource> inbox_notice() const;
    // 注册私聊中实际作出选择和比较已见亲历的两个入口。
    void register_experience_tools();
    // 将亲历选择作为真实答复交付，当前原话与投递一起核实。
    std::unique_ptr<agent::ToolWork> choose(const agent::ToolInvocation& invocation);
    // 只比较本轮已查回的独立经历。
    std::unique_ptr<agent::ToolWork> review_experience(const agent::ToolInvocation& invocation);
    // 投影亲历及其解释，历史快照只保留本次读取的数量。
    agent::DecisionStatusSource experience_source(std::uint64_t turn, const nlohmann::json& selection) const;
    // 投影本轮获准读取的任务、原行动或原回执，禁止历史快照重新展开。
    agent::DecisionStatusSource task_source(std::uint64_t fact, const nlohmann::json& selection) const;
    // 为主人接续查回当前档案中仍获准的一份任务概览。
    std::optional<agent::DecisionStatusSource> resumed_task_source(std::string_view reference, std::uint64_t message) const;
    // 为明确接续的主人私聊配置一次只读复核和当前状态采样。
    std::function<std::optional<agent::DecisionStatusSource>()> prepare_resume_check(agent::RunOptions& options,
        const std::string& reference,std::uint64_t message);
    // 把本体写下的解释和带角色的任务证据分别装入当前私聊。
    agent::DecisionStatusSource understanding_source(std::uint64_t turn, const nlohmann::json& selection) const;
    // 把跨渠道证据与本体解释按不同字段装配到私聊。
    agent::DecisionStatusSource case_source(agent::StepId step,const nlohmann::json& result) const;
    // 仅在当前私人回合交付跨渠道判断及其两份原件。
    agent::DecisionStatusSource observation_source(std::uint64_t turn,const nlohmann::json& result) const;
    // 封装记忆工具的确定回执及效果。
    static std::unique_ptr<agent::ToolWork> memory_receipt(nlohmann::json value, agent::ToolEffect effect, bool ok = true);
    // 核实原回合与实际收件后，根据模型判断收录当前原话。
    std::unique_ptr<agent::ToolWork> consider_memory(const agent::ToolInvocation& invocation);
    // 处理本体已准备好的语气整理，失败保留原待办。
    void settle_tone();
    // 写入已结算任务并停止依赖已受反驳知识的在途交付。
    void persist_task(const nlohmann::json& task);
    // 仅按实际入口绑定摘要投影与检查点。
    bool prepare_recent_context(agent::RunOptions& options);
    // 为重启后的第一轮主人私聊装配当前仍获准的摘要与待查号。
    std::optional<agent::DecisionStatusSource> restored_recent_context();
    // 在每次送模前读取当前实际受众可用的语气材料。
    std::optional<agent::DecisionStatusSource> tone_projection(std::string_view prompt,bool first_decision) const;
    // 每轮先选一批证据，有出处的主题和文档可按原号展开。
    std::unique_ptr<agent::ToolWork> search_memory(const agent::ToolInvocation& invocation);
    // 仅用本轮上一决策可见的两份原件提交复盘关系。
    std::unique_ptr<agent::ToolWork> reflect_memory(const agent::ToolInvocation& invocation);
    // 取业务线程已有的实收与待写原件，为本次决策提供带版本的采样。
    agent::DecisionStatusSource delivery_status() const;
    // 使用原回合及渠道投递号保存发言，写盘失败时保留原件。
    nlohmann::json reply(agent::RunId run, const std::string& suffix, const std::string& text, const nlohmann::json& experience = nullptr);
    // 按本轮的实际发言裁定是否需要另行交付最终文本。
    void final_reply(agent::RunId run, const std::string& text);
    // 提交原投递并以数据库消息号记录渠道实效。
    std::int64_t commit_reply(const nlohmann::json& envelope,const ChatOrigin& origin);
    // 登记仅限主人私聊的领域发现、提案及查证工具。
    void register_delegation_tool();
    // 从主人原话执行显式控制，复用主聊天的投递身份。
    void delegation_command(const ChatOrigin& origin,const std::string& text);
    // 写入与原委托或原命令绑定的系统反馈，重启后使用同一投递身份。
    void delegation_notice(const ChatOrigin& origin,const std::string& key,const std::string& text);
    Application& app_;
    std::shared_ptr<MessageStore> store_;
    std::string instance_;
    DomainDelegations delegations_;
    std::int64_t delegation_cursor_=0;
    bool delegation_due_=false;
    std::chrono::steady_clock::time_point delegation_poll_{};
    nlohmann::json offered_domains_;
    std::int64_t memory_revision_;
    std::string memory_binding_ = "main";
    bool owner_memory_turn_ = false;
    std::optional<std::int64_t> incoming_memory_;
    struct TaskResume { std::uint64_t message; std::string reference; bool owner_only,check_live; };
    std::optional<TaskResume> incoming_task_;
    bool resume_context_current_=true;
    // 主人明确约束当前检索时，共用同一份正向原话、排除对象及下一步。
    struct LookupScope {
        enum Mode { ordinary, target, stop, clarify } mode=ordinary;
        bool revises=false,continue_previous=false;
        std::string positive;
        std::vector<std::string> excluded;
        // 从本次主人原话提取可核实的直接检索约束。
        static LookupScope read(std::string_view text,bool supplement=false);
        // 正向定位须由完整原话支持；有登记对象的档案自行按身份执行排除。
        bool allows(const std::vector<std::string>& topics,bool registered_objects=false) const;
    } lookup_;
    // 装配下一步时逐条采用本回合的新补充，归还被取代的原件与续读资格。
    void update_lookup();
    std::uint64_t lookup_input_=0,lookup_revision_=0;
    bool lookup_revised_=false,comparison_ambiguous_=false;
    std::optional<agent::DecisionStatusSource> lookup_themes_;
    std::optional<agent::DecisionStatusSource> search_result_;
    std::vector<std::string> unresolved_comparison_topics_;
    std::optional<std::string> tone_read_,tone_pending_;
    const ToneRecallOptions tone_recall_;
    const bool recent_summary_;
    bool restore_recent_due_ = true;
    std::int64_t incoming_dialogue_ = 0;
    bool tone_due_=true,tone_context_current_=true;
    std::optional<std::pair<agent::RunId,nlohmann::json>> watched_task_;
    std::deque<nlohmann::json> unsaved_tasks_;
    bool idle_review_due_ = true;
    bool letters_due_=true;
    std::int64_t letter_in_flight_=0;
    runtime::DomainId letter_sender_=0;
    events::MailboxId letter_box_{};
    std::shared_ptr<TaskReflection> reflection_;
    std::uint64_t search_step_ = 0;
    SoftwareLog* log_;
    ChatLog chat_log_;
    RunLog* trace_;
    std::function<void(const std::string&)> reply_sink_;
    std::unique_ptr<agent::ToolCatalog> reply_tools_;
    std::map<std::string,nlohmann::json> explicit_deliveries_;
    std::uint64_t output_input_ = 0;
    std::optional<StoredMessage> delivered_;
    std::uint64_t context_floor_ = 0;
    // 写盘积压连同原提交键保存，独占锁期间仍能定位旧回执或回复。
    struct PendingWrite { ChatOrigin origin; nlohmann::json value; };
    std::map<std::int64_t,PendingWrite> retry_;
    std::map<std::uint64_t,ChatOrigin> queued_;
    std::map<std::pair<std::uint64_t,std::uint64_t>,ChatOrigin> appended_;
    // 在原件仍可读取时固定回复来源，后续写锁不会抹去提交身份。
    void bind_parent(agent::RunId run,const ChatOrigin& origin);
    std::pair<agent::RunId,std::int64_t> parent_{};
    ChatOrigin parent_origin_;
    nlohmann::json parent_receipt_;
    std::map<std::string,PendingWrite> replies_;
    struct PendingInput { nlohmann::json envelope; std::int64_t stored_utc_ms; ChatOrigin origin; bool write_failed; };
    std::map<std::int64_t,PendingInput> pending_;
    std::chrono::steady_clock::time_point retry_at_{};
};
}
