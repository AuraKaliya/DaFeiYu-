#include "application.hpp"
#include <dafeiyu/composer_message.hpp>
#include "workspace_environment.hpp"
#include "room_decision_feed.hpp"
#include "host_settings.hpp"
#include "run_log.hpp"
#include "software_log.hpp"
#include "plugin_logging.hpp"
#include "main_messages.hpp"
#include "task_reflection.hpp"
#include <dafeiyu/digest.hpp>
#include <dafeiyu/readback_abi_v2.h>
#include <dafeiyu/utf8.hpp>
#include <dafeiyu/model_client.hpp>
#include <algorithm>
#include <array>
#include <utility>
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
// 创建 Trace 时只取当前启动的身份，未启用软件日志的调用方仍可独立录制。
std::shared_ptr<RunLog> open_trace(const ApplicationRunConfig& run) {
    if (run.trace_directory.empty()) return {};
    const auto log=run.software_log.lock();
    return std::make_shared<RunLog>(run.trace_directory,log ? log->instance() : std::string{});
}
// 将原件校验失败与暂时写盘失败分开，接纳队列可据此结算或暂停。
void revoke_user_memory(MainMessages* messages, std::string_view reference, std::uint64_t source_message) {
    if (!messages || !std::in_range<std::int64_t>(source_message)) throw InvalidMemoryRevocation("memory: unavailable profile or source");
    try { messages->change_memory(reference,std::nullopt,static_cast<std::int64_t>(source_message)); }
    catch (const std::invalid_argument& error) { throw InvalidMemoryRevocation(error.what()); }
}
// 固定应用的编译配置、已知源码提交及后端公开档案。
agent::RunVersionLabels build_labels(std::optional<std::string> model_profile) {
    agent::RunVersionLabels labels;
    labels.build = DFY_APPLICATION_BUILD;
    if (std::string_view(DFY_APPLICATION_COMMIT).size()) labels.application_commit = DFY_APPLICATION_COMMIT;
    labels.model_profile = std::move(model_profile);
    return labels;
}

// 从明确的包工具 ID 取得包名称，避免根据局部名称选择实例。
std::string_view package_of(std::string_view id) {
    const auto separator = id.find('/');
    if (separator == std::string_view::npos || !separator || separator+1 == id.size())
        throw std::invalid_argument("tool: expected package/tool ID");
    return id.substr(0,separator);
}

struct ReaderIdentity { std::string binding; bool legacy; };
// 从实际加载的提供方核实工具值和对象，能力缺失或异常均不给接续授权。
std::optional<ReaderIdentity> classify_reader(plugins::PluginInstance& owner,const std::string& reader,std::string_view value) {
    try {
        const auto cap=owner.query<dfy_v2_readback_api>(DFY_V2_READBACK_INTERFACE,DFY_V2_READBACK_VERSION);
        if (!cap || value.size()>1024) return {};
        const auto local=std::string_view(reader).substr(reader.find('/')+1);
        return owner.invoke(*cap,[&](const auto& api,auto* native)->std::optional<ReaderIdentity> {
            dfy_v2_readback_value out{sizeof(out)};
            dfy_v2_error error{};
            if (!api.classify || api.classify(native,{local.data(),local.size()},{value.data(),value.size()},&out,&error)!=DFY_V2_OK ||
                error.length || out.struct_size!=sizeof(out) || out.recognized!=1 || out.legacy>1 || out.reserved ||
                !out.binding.length || out.binding.length>128 || !out.binding.data) return {};
            std::string binding(out.binding.data,static_cast<std::size_t>(out.binding.length));
            if (!runtime::valid_utf8(binding) || binding.find(char{})!=binding.npos) return {};
            const auto legacy=out.legacy && out.legacy_package_version.data && out.legacy_package_version.length<=64 &&
                std::string_view(out.legacy_package_version.data,static_cast<std::size_t>(out.legacy_package_version.length))==owner.plugin_version();
            return ReaderIdentity{std::move(binding),legacy};
        });
    } catch (const std::exception&) {return {};}
}
// 校验无参数契约，确保前后两次读针对同一个插件状态。
void require_parameterless(const agent::ToolSnapshot& scope) {
    const auto tools = scope.definitions();
    if (tools.size() != 1 || !nlohmann::json::parse(tools.front().parameters).at("properties").empty())
        throw std::invalid_argument("verification: parameterless tools required");
}
}

// 装配内置结构化 Provider，普通问答沿用同一后端和上下文。
Application::Application(model::Config config, const std::filesystem::path& packages, const std::filesystem::path& user_data)
    : Application(std::move(config),packages,user_data,model::Backend{model::complete_response}) {}

// 用同一宿主身份装配信箱，并让正式会话与插件共享有界事件通道。
// 步骤：固定工具时钟与通信资源 → 创建插件目录与会话 → 绑定会话服务及公开构建标签。
Application::Application(model::Config config, const std::filesystem::path& packages, const std::filesystem::path& user_data,
    model::Backend backend, ApplicationRunConfig run)
    : tool_clock_(std::move(run.tool_clock)),
      channel_(std::make_shared<events::BroadcastChannel>(std::make_shared<events::EventStore>(256,64),16,8)),
      mailbox_host_{std::make_shared<events::Mailboxes>(events::MailboxLimits{52,16,128,16*1024}),runtime::next_domain()},
      dialogue_sender_(runtime::next_domain()),
      dialogue_mailbox_(mailbox_host_.network->open(mailbox_host_.identity,dialogue_sender_,dialogue_text_limit)),
      room_sender_(runtime::next_domain()), room_mailbox_(mailbox_host_.network->open(mailbox_host_.identity,room_sender_)),
      plugins_(packages,user_data,channel_,16,mailbox_host_),
      host_settings_(std::make_shared<HostSettings>(run.manage_host_settings ? user_data : std::filesystem::path{},config.provider,config.timeout_ms)),
      model_config_(std::move(config)), model_backend_(std::move(backend)),
      labels_(build_labels(std::move(run.model_profile))),
      persona_(load_persona(user_data)),
      run_log_(open_trace(run)),
      session_(model_config_,channel_,model_backend_,4,run_log_ ? run_log_->sinks("main") : agent::RunCaptureSinks{}),
      conversation_(session_,labels_,&plugins_,&persona_,room_decision_feed(room_)),
      mailbox_intake_(mailbox_host_,conversation_,run_log_,&plugins_),
      interactions_(plugins_,mailbox_host_,mailbox_intake_,tool_clock_,run_log_,run.wake_for_plugin_mail),
      subagents_(std::make_shared<Subagents>(plugins_,model_config_,channel_,model_backend_,labels_,tool_clock_,persona_,run_log_)) {
    if (!tool_clock_) throw std::invalid_argument("application: tool clock required");
    plugins_.enable_agents(subagents_);
    if (const auto log = run.software_log.lock()) {
        plugins_.enable_log(plugin_logging(log));
        if (!plugins_.directory_error().empty()) log->record(SoftwareEvent::plugin_catalog,SoftwareResult::failed);
        // 把本进程的插件加载、停止受阻和实际卸载写入软件日志。
        // 步骤：核对可能晚于 Application 收尾的弱引用 → 按实例阶段映射真实结果和耗时。
        plugins_.observe_lifecycle([weak=run.software_log](const plugins::LifecycleNotice& notice) {
            const auto log = weak.lock();
            if (!log) return;
            using Stage = plugins::LifecycleStage;
            using Stop = plugins::ShutdownResult;
            SoftwareFields fields{.plugin_instance=notice.instance};
            if (notice.stage==Stage::load) {
                fields.plugin_code = notice.load_status;
                log->record(SoftwareEvent::plugin_load,notice.load_status ? SoftwareResult::failed : SoftwareResult::ok,fields);
            } else if (notice.stage==Stage::unloaded) {
                fields.duration_ms = notice.wait.count();
                log->record(SoftwareEvent::plugin_unloaded,SoftwareResult::ok,fields);
            } else {
                fields.plugin_code = static_cast<std::uint32_t>(notice.stop_status);
                const auto result = notice.stop_status==Stop::pending ? SoftwareResult::pending :
                    notice.stop_status==Stop::failed ? SoftwareResult::failed : SoftwareResult::busy;
                log->record(SoftwareEvent::plugin_stop,result,fields);
            }
        });
    }
    // 接纳发生在原 DLL 调用内，原生观察者在宿主下一次推进时调用。
    plugins_.capture_events([log = std::weak_ptr(run_log_), queue = std::weak_ptr(captured_)](const auto& event) {
        if (const auto trace = log.lock()) trace->append("event.captured",{{"eventDomain",event.id.domain},{"event",event.id.sequence},
            {"plugin",event.plugin},{"instance",event.owner},{"type",event.type},{"version",event.version},{"body",event.payload}});
        if (const auto captured = queue.lock()) {
            constexpr std::size_t capacity = plugins::PluginInstance::maximum_instances*16;
            if (captured->pending.size() == capacity) { ++captured->dropped; return; }
            captured->pending.push_back({DFY_V2_TRANSITION_EVENT_CAPTURED,event.owner,event.id,event.type});
        }
    });
    const events::MailboxCategory enabled[] = {{"room.addressed",1}};
    mailbox_intake_.watch(room_mailbox_,run.wake_for_room_address ? std::span<const events::MailboxCategory>(enabled) :
        std::span<const events::MailboxCategory>{},[](const auto& item) -> std::optional<MailboxProjection> {
            if (item.event.payload->descriptor()->name() != "room.addressed") return {};
            return MailboxProjection{std::string(item.event.payload->find("text")->as_string())};
        },MailboxPriority::normal,{},{},{},true);
}

// 数据目录所有者在开始处理命令前绑定唯一的持久消息入口。
void Application::bind_messages(std::shared_ptr<MessageStore> store, const std::string& instance, SoftwareLog* log,
    ToneRecallOptions tone_recall, bool recent_summary) {
    subagents_->bind_memory(store);
    auto reflection = std::make_shared<TaskReflection>(store,model_config_,model_backend_,persona_,tool_clock_,run_log_.get());
    main_messages_ = std::make_shared<MainMessages>(*this,std::move(store),instance,log,run_log_.get(),model_backend_.structured,
        std::move(reflection),std::move(tone_recall),recent_summary);
    conversation_.main_messages_ = main_messages_.get();
    subagents_->on_letter([inbox=std::weak_ptr(main_messages_)]{if (auto m=inbox.lock()) m->letters_ready();});
    main_messages_->restore();
}

// 只读取本次记录位置，不打开原始会话或推进工作。
std::filesystem::path Application::trace_file() const { return run_log_ ? run_log_->path() : std::filesystem::path{}; }

// 保持已获准自动启动的队首优先，再从直接对话信箱接纳新轮。
agent::TurnDiagnostics Application::submit_dialogue(const std::string& text, std::optional<std::int64_t> event_utc_ms, bool include_mail,
    std::uint64_t source_message) {
    const auto& display = conversation_.display();
    if (!display.queue.empty() && !display.queue_paused) throw std::logic_error("dialogue: next message already queued");
    return begin_dialogue(text,{},event_utc_ms,include_mail,source_message);
}

// 将收到的真人补充绑定原会话，收件和实际送模分别记录。
// 步骤：核对可见回合 → 交给正式 Session → 把接纳身份与原话关联到本机 Trace。
agent::InputReceipt Application::append_dialogue(agent::RunId expected, std::string text, std::optional<std::int64_t> event_utc_ms,
    std::uint64_t source_message) {
    const auto& turns = conversation_.display().turns;
    if (turns.empty() || turns.back().run != expected) return {agent::InputAdmission::closed};
    if (text.size()>dialogue_text_limit || text.find_first_not_of(" \t\r\n")==std::string::npos || !runtime::valid_utf8(text))
        return {agent::InputAdmission::rejected};
    auto received = receive_dialogue(text,"dialogue.append");
    std::function<void()> before_register;
    if (const auto reference = memory_revocation_reference(text)) {
        before_register = [this,reference,source_message] { revoke_user_memory(main_messages_.get(),*reference,source_message); };
    }
    const auto receipt = session_.append_input(expected,std::move(received.first),event_utc_ms,source_message,before_register);
    if (run_log_ && receipt.state == agent::InputAdmission::accepted) {
        const auto& input = conversation_.current_->inputs().back();
        run_log_->mail("mail.dispatched",dialogue_mailbox_.value,dialogue_sender_,received.second,"dialogue.append",input.text,expected,input.source_message);
        nlohmann::json record{{"session",expected.session},{"run",expected.sequence},{"message",input.message},{"body",input.text}};
        if (input.source_message) record["channelMessage"] = std::to_string(input.source_message);
        run_log_->append("dialogue.input_accepted",record);
    }
    return receipt;
}

// 由本体的直接对话信箱统一签收用户原话，等待或追加不提前启动新轮。
// 步骤：分配发送序号 → 投递到主聊天信箱 → 取回同一信封的原文。
std::pair<std::string,events::EventId> Application::receive_dialogue(const std::string& text, const char* category) {
    if (dialogue_sequence_ == UINT64_MAX) throw std::overflow_error("dialogue: mailbox sequence exhausted");
    auto& mail = *mailbox_host_.network;
    const auto receipt = mail.deliver(dialogue_sender_,dialogue_mailbox_,dialogue_sequence_+1,
        events::mailbox_text(category,1,text,dialogue_text_limit));
    if (receipt.state != events::DeliveryState::accepted) throw std::logic_error("dialogue: unexpected acceptance state");
    ++dialogue_sequence_;
    if (run_log_) run_log_->mail("mail.accepted",dialogue_mailbox_.value,dialogue_sender_,receipt.event,category,text);
    const auto received = mail.read(mailbox_host_.identity,dialogue_mailbox_);
    const auto& event = received.event.get();
    const auto original = event.payload->find("text")->as_string();
    if (run_log_) run_log_->mail("mail.received",dialogue_mailbox_.value,dialogue_sender_,event.id,category,original);
    return {std::string(original),event.id};
}

// 在原工作退出后启动新轮，本次进程的事件号和跨重启的渠道原件号各自保留。
// 步骤：复核可接纳状态 → 复用信封或在当前实例签收原话 → 记录两件来源所属的回合。
agent::TurnDiagnostics Application::begin_dialogue(const std::string& text, std::optional<events::EventId> queued_mail, std::optional<std::int64_t> event_utc_ms,
    bool include_mail, std::uint64_t source_message) {
    if (conversation_.busy() || !conversation_.accepting()) throw std::logic_error("session: wait for the current request to finish");
    const auto category = queued_mail ? "dialogue.enqueue" : "dialogue.text";
    const auto received = queued_mail && queued_mail->sequence ? std::pair{text,*queued_mail} : receive_dialogue(text,category);
    if (const auto reference = memory_revocation_reference(received.first)) revoke_user_memory(main_messages_.get(),*reference,source_message);
    // 显式收录和旧任务私聊单独入轮，待收信件保留在原信箱。
    const bool capture = main_messages_ && !queued_mail && memory_capture_topic(received.first).has_value();
    const bool multipart=received.first.starts_with(model::composer_prefix);
    const auto result = mailbox_intake_.submit_dialogue(received.first,event_utc_ms,include_mail && !capture && !multipart,source_message);
    if (run_log_) run_log_->mail("mail.dispatched",dialogue_mailbox_.value,dialogue_sender_,received.second,
        category,received.first,agent::RunId{result.session,result.turn},source_message);
    return result;
}

// 为用户指明的一个只读工具接纳运行。
agent::TurnDiagnostics Application::submit_read_only(const std::string& tool_id, const std::string& prompt, const std::filesystem::path& workspace) {
    return submit_tool(tool_id,prompt,false,workspace);
}

// 由用户指明一个工具，写入必须经过具体调用的确认。
agent::TurnDiagnostics Application::submit_confirmed(const std::string& tool_id, const std::string& prompt, const std::filesystem::path& workspace) {
    return submit_tool(tool_id,prompt,true,workspace);
}

// 从活动实例准备本轮的工具注册。
// 步骤：核对会话空闲 → 定位原活动实例 → 在临时目录注册并返回所有权。
Application::PreparedTools Application::prepare_tools(std::string_view package) {
    if (conversation_.busy()) throw std::logic_error("session: wait for the current request to finish");
    const auto instance = plugins_.instance(std::string(package));
    if (instance->phase() != plugins::InstancePhase::active) throw std::invalid_argument("tool: plugin instance is not active");
    auto catalog = std::make_shared<agent::ToolCatalog>(64);
    auto registration = std::make_unique<plugins::PluginTools>(instance,catalog);
    return {instance,std::move(catalog),std::move(registration)};
}

// 为原档案声明的同一对象只授予一个读口，执行及取证都复核原实例和对象。
// 步骤：读取领域分类 → 比对归档版本与对象 → 冻结读口 → 返回值复核。
std::function<bool(std::string_view)> Application::prepare_resume_reader(agent::RunOptions& options,const TaskResumeTarget& target) {
    if (options.tools) return {};
    try {
        auto prepared=prepare_tools(package_of(target.reader));
        auto scope=prepared.catalog->snapshot(std::span(&target.reader,1));
        require_parameterless(scope);
        const auto identity=classify_reader(*prepared.instance,target.reader,target.expected);
        if (!identity) return {};
        const auto description=scope.descriptions().front();
        if (target.tool_version) {
            if (description.version!=target.tool_version || description.plugin_version!=target.package_version ||
                identity->binding!=target.binding) return {};
        } else if (!identity->legacy || !target.package_version.empty()) return {};
        auto valid=[instance=prepared.instance,reader=target.reader,binding=identity->binding,
            registration=std::shared_ptr<plugins::PluginTools>(std::move(prepared.registration))](std::string_view value) {
            const auto current=classify_reader(*instance,reader,value);
            return current && current->binding==binding;
        };
        options.policy.tool_limit=1;
        options.tools=std::move(scope);
        return valid;
    } catch (const std::exception&) {return {};}
}

// 从用户指定的已加载实例授予一个工具。
// 步骤：准备原实例注册 → 固定确认策略和范围 → 接纳并保留原注册。
agent::TurnDiagnostics Application::submit_tool(const std::string& tool_id, const std::string& prompt, bool confirm_changes, const std::filesystem::path& workspace) {
    auto prepared = prepare_tools(package_of(tool_id));
    agent::RunOptions options;
    options.now = tool_clock_;
    options.tools = prepared.catalog->snapshot(std::span(&tool_id,1),confirm_changes);
    options.policy.confirm_changes = confirm_changes;
    options.confirmation_caller = caller_;

    if (!workspace.empty())
        options.decision_status = agent::DecisionStatusOptions{"main",[source=workspace_environment(workspace)] { return std::vector{source}; }};
    const auto scope = *options.tools;
    const auto accepted = conversation_.submit(prompt,std::move(options),false,nullptr,DialogueAudience::private_task);
    if (main_messages_) main_messages_->watch_task(accepted,prompt,tool_id,prepared.instance->generation(),scope);
    tool_registration_.emplace(ToolRegistration{accepted.turn,prepared.instance,std::move(prepared.registration)});
    return accepted;
}

// 在原 Session 中开启有实际读回条件的单步任务。
// 步骤：核对同实例及无参读写契约 → 固定原运行预算和证明条件 → 接纳后绑定工具与验证责任。
agent::TurnDiagnostics Application::submit_verified(const std::string& reader, const std::string& change, const std::string& expected,
    const std::string& prompt,std::optional<ComparisonTag> comparison) {
    if (comparison) {
        if (!main_messages_) throw std::invalid_argument("comparison: persistent profile required");
        main_messages_->validate_case(*comparison);
    }
    if (prompt.find_first_not_of(" \t\r\n") == std::string::npos) throw std::invalid_argument("verification: user goal required");
    const auto package = package_of(reader);
    if (package_of(change) != package) throw std::invalid_argument("verification: tools must use the same plugin instance");
    auto prepared = prepare_tools(package);
    auto reader_scope=prepared.catalog->snapshot(std::span(&reader,1));
    require_parameterless(reader_scope);
    nlohmann::json resume_reader;
    if (main_messages_) {
        // 当前版本即使未声明读回能力，也要区别于真正的旧档案。
        resume_reader={{"packageVersion",std::string(prepared.instance->plugin_version())}};
        if (const auto identity=classify_reader(*prepared.instance,reader,expected)) {
            resume_reader["toolVersion"]=reader_scope.descriptions().front().version;
            resume_reader["binding"]=identity->binding;
        }
    }
    const auto write_scope = prepared.catalog->snapshot(std::span(&change,1),true);
    require_parameterless(write_scope);
    if (!write_scope.permits_state_changes()) throw std::invalid_argument("verification: state-changing tool required");

    agent::RunOptions options;
    options.now = tool_clock_;
    const std::array ids{reader,change};
    options.tools = prepared.catalog->snapshot(ids,true);
    options.planning = agent::PlanLimits{1,1};
    options.confirmation_caller = caller_;
    options.policy.confirm_changes = true;
    options.policy.tool_limit = 3;
    options.confirmation_limit = 1;
    options.version_labels.prompt_template = "app.verified-state-v1";
    const auto now = options.now();
    const auto duration = std::chrono::duration_cast<agent::ToolTime::duration>(options.timeout);
    if (now > agent::ToolTime::max()-duration) throw std::overflow_error("verification: deadline overflow");
    const auto deadline = now+duration;
    options.deadline = deadline;
    auto verifier = std::make_unique<ToolVerification>(reader,change,expected,prepared.instance->generation(),deadline);

    const auto goal = prompt+"\nWithin one plan step, make exactly three separate tool calls in this order: "+
        reader+", "+change+", "+reader+". Then summarize the outcome. The host verifies the final state.";
    const auto accepted = conversation_.submit(goal,std::move(options),false,nullptr,DialogueAudience::private_task);
    if (main_messages_) main_messages_->watch_task(accepted,prompt,change,prepared.instance->generation(),write_scope,expected,std::move(comparison),std::move(resume_reader));
    tool_registration_.emplace(ToolRegistration{accepted.turn,prepared.instance,std::move(prepared.registration)});
    verification_.emplace(VerificationReport{{accepted.session,accepted.turn},{}});
    verifier_ = std::move(verifier);
    return accepted;
}

// 安全重复提交受控任务，不因丢失回执创建第二次动作。
// 步骤：校验请求及范围 → 核对原回执或顺序 → 完整准备摘要 → 接纳一次并发布原回执。
TaskAdmission Application::submit_verified_once(std::uint64_t command, const std::string& reader, const std::string& change,
    const std::string& expected, const std::string& prompt,std::optional<ComparisonTag> comparison) {
    if (!command) throw std::invalid_argument("task: positive request required");
    auto& slot = task_receipts_[(command-1)%task_receipts_.size()];
    if (command <= task_watermark_ && (!slot || slot->command != command)) throw std::invalid_argument("task: request receipt expired");
    if (command > task_watermark_ && command-task_watermark_ != 1) throw std::invalid_argument("task: request sequence gap");
    if (reader.size() > 128 || change.size() > 128 || expected.size() > 1024 || prompt.size() > 1024*1024)
        throw std::length_error("task: command exceeds input limits");

    auto fields=nlohmann::json::array({reader,change,expected,prompt});
    if (comparison) fields.push_back({comparison->name,comparison->checkpoint});
    auto digest = platform::sha256(fields.dump());
    if (command <= task_watermark_) {
        if (slot->digest != digest) throw std::invalid_argument("task: request body conflicts with receipt");
        return {slot->accepted,true};
    }

    const auto accepted = submit_verified(reader,change,expected,prompt,std::move(comparison));
    slot.emplace(TaskReceipt{command,std::move(digest),accepted});
    task_watermark_ = command;
    return {accepted,false};
}

// 从有界回执取得原运行，缺失身份不解释成可以执行新任务。
std::optional<agent::RunId> Application::task_run(std::uint64_t command) const noexcept {
    if (!command) return {};
    const auto& slot = task_receipts_[(command-1)%task_receipts_.size()];
    if (!slot || slot->command != command) return {};
    return agent::RunId{slot->accepted.session,slot->accepted.turn};
}

// 在一次只读查询中返回同一运行的状态和验证判断。
// 步骤：读取状态并核对可查身份 → 匹配原读回记录 → 投影退出时的最终判断。
std::optional<RunStatusSnapshot> Application::run_status(std::optional<agent::RunId> expected) const noexcept {
    const auto status = conversation_.status();
    if (!status) return {};
    const agent::RunId run{status->session,status->turn};
    if (expected && *expected != run) return {};

    RunStatusSnapshot snapshot{*status,{}};
    if (verification_ && verification_->run == run) {
        snapshot.verification = verification_;
        if (!snapshot.verification->match && status->exit != runtime::OperationState::pending)
            snapshot.verification->match = agent::ObservationMatch::unknown;
    }
    return snapshot;
}

// 复用同一运行快照给出原读回判断。
std::optional<VerificationReport> Application::verification() const noexcept {
    const auto snapshot = run_status();
    return snapshot ? snapshot->verification : std::nullopt;
}

// 从原活动回合读取确认值。
std::vector<agent::ConfirmationSnapshot> Application::confirmations() const {
    if (conversation_.current_) return conversation_.current_->confirmations();
    return {};
}

// 由宿主固定审批对象，用户命令只提供请求、修订和决定。
// 步骤：复用原决定或拒绝冲突 → 复核实例及证据 → 交给原会话 → 保留值回执。
agent::ConfirmationReceipt Application::decide(runtime::DomainId request, std::uint64_t revision, bool approve) {
    if (!request || !revision) throw std::invalid_argument("confirmation: request and revision required");
    for (const auto& saved : decisions_) if (saved.receipt.request == request) {
        if (saved.expected != revision || saved.approve != approve) throw std::invalid_argument("confirmation: decision receipt conflict");
        return saved.receipt;
    }

    collect_tool_registration();
    advance_verification();
    const auto values = confirmations();
    const auto found = std::find_if(values.begin(),values.end(),[request](const auto& value) { return value.id == request; });
    if (found == values.end()) throw std::invalid_argument("confirmation: request unavailable");
    if (approve && found->state == agent::ConfirmationState::waiting && verification_ &&
        found->target.attempt.step.run == verification_->run &&
        (!verifier_ || !verifier_->can_approve(found->target,tool_clock_())))
        throw std::invalid_argument("verification: original read evidence is unavailable");

    const auto receipt = session_.decide(caller_,{request,request,revision,found->target,approve});
    decisions_[next_decision_] = {receipt,revision,approve};
    next_decision_ = (next_decision_+1)%decisions_.size();
    return receipt;
}

// 按原运行身份与实例寿命撤销已失效的目录授权。
void Application::collect_tool_registration() noexcept {
    if (!tool_registration_) return;
    const auto status = conversation_.status();
    const auto instance = tool_registration_->instance.lock();
    if (!status || status->turn != tool_registration_->turn || status->exit != runtime::OperationState::pending ||
        !instance || instance->phase() != plugins::InstancePhase::active) tool_registration_.reset();
}

// 从现有运行推进验证并关闭无法验证的任务。
// 步骤：匹配原回合和实例 → 读取实际工具证据 → 保存判定并按结果请求停止或释放证明状态。
void Application::advance_verification() {
    if (!verifier_) return;
    const auto& run = conversation_.current_;
    if (!run || run->run_id() != verification_->run || !tool_registration_) verifier_->unavailable();
    else {
        try { verifier_->advance(session_,*run,caller_,tool_clock_()); }
        catch (...) { verifier_->unavailable(); }
    }
    if (const auto match = verifier_->match()) {
        verification_->match = match;
        if (*match != agent::ObservationMatch::satisfied && run && run->run_id() == verification_->run)
            run->request_cancel(runtime::CancelReason::owner_stop);
        verifier_.reset();
    }
}

// 按活动插件实例启用独立陪伴会话。
// 步骤：核对主入口和原会话 → 创建新绑定 → 发布宿主会话身份。
runtime::DomainId Application::open_companion(const std::string& package) {
    if (!session_.accepting()) throw std::logic_error("companion: application closing");
    const auto instance = plugins_.instance(package);
    if (instance->phase() != plugins::InstancePhase::active) throw std::invalid_argument("companion: inactive provider");
    if (companion_ && !companion_->closed()) {
        const auto original = companion_->status();
        if (!original.stopping && original.instance == instance->generation()) return original.session;
        throw std::logic_error("companion: previous session has not exited");
    }
    companion_ = std::make_unique<CompanionSession>(instance, model_config_, channel_, model_backend_, labels_, tool_clock_, mailbox_host_, run_log_);
    return companion_->id();
}

// 将明确指定的用户意图投递到当前陪伴会话。
agent::TurnDiagnostics Application::submit_companion(runtime::DomainId session, const std::string& prompt) {
    if (!session_.accepting() || !companion_ || companion_->id() != session) throw std::invalid_argument("companion: stale session");
    return companion_->submit(prompt);
}

// 停止原游戏会话，旧界面不能停止替换后的实例。
void Application::stop_companion(runtime::DomainId session) {
    if (!companion_ || companion_->id() != session) throw std::invalid_argument("companion: stale session");
    companion_->request_stop();
}

// 复制最近的子会话状态，不推进模型或游戏。
std::optional<CompanionStatus> Application::companion_status() const {
    return companion_ ? std::optional(companion_->status()) : std::nullopt;
}

// 在同一个宿主推进节拍中请求原实例的状态。
std::uint64_t Application::refresh_companion(runtime::DomainId session) {
    if (!session_.accepting() || !companion_ || companion_->id() != session) throw std::invalid_argument("companion: stale session");
    return companion_->refresh();
}

// 返回当前可接收消息的角色地址。
std::optional<CompanionAddress> Application::companion_address() const {
    return companion_ ? companion_->address() : std::nullopt;
}
// 显式启用原会话绑定的游戏玩家入口。
void Application::listen_companion(runtime::DomainId session) {
    if (!session_.accepting() || !companion_ || companion_->id() != session) throw std::invalid_argument("companion: stale session");
    companion_->listen();
}
// 查询已验证的玩家身份及读取进度，不触发动作。
std::optional<PlayerInboxStatus> Application::companion_inbox(runtime::DomainId session) const {
    if (!companion_ || companion_->id() != session) return {};
    return companion_->inbox_status();
}
// 根据最近确认的角色状态回答位置，需要新样本时发起一次读取。
LocationAnswer Application::locate_companion(runtime::DomainId session, LocationPurpose purpose) {
    if (!companion_ || companion_->id() != session) throw std::invalid_argument("companion: stale location query");
    if (!session_.accepting()) return {LocationBasis::disconnected, companion_->state().last, 0};
    return companion_->locate(purpose);
}
// 按原会话与任务读取伙伴已记录的消息及回执。
std::optional<CompanionBoard> Application::companion_board(runtime::DomainId session,
    std::optional<std::uint64_t> task, std::uint64_t after_message) const {
    if (!companion_ || companion_->id() != session) return {};
    return companion_->board(task, after_message);
}
// 由主侧向原会话发送业务消息，使用宿主绑定的方向。
std::uint64_t Application::send_companion(const CompanionAddress& address, CompanionMessageKind kind,
    std::uint64_t command, std::uint64_t reply_to, const std::string& text) {
    if (!session_.accepting() || !companion_ || companion_->id() != address.session) throw std::invalid_argument("companion: stale session");
    return companion_->send(address, kind, command, reply_to, text);
}
// 读取指定会话的业务历史，不将正文混入公开诊断。
CompanionDelta Application::companion_messages(runtime::DomainId id, std::uint64_t after) const {
    if (!companion_ || companion_->id() != id) throw std::invalid_argument("companion: stale session");
    return companion_->messages(after);
}

// 查询原会话的世界观察，旧会话不能读到替换后的状态。
std::optional<CompanionState> Application::companion_state(runtime::DomainId session) const {
    if (!companion_ || companion_->id() != session) return {};
    return companion_->state();
}

// 使用原会话和回合身份读取受信调用者需要的正文回执。
std::optional<CompletedTurn> Application::companion_result(agent::RunId run) const {
    if (!companion_ || companion_->id() != run.session) return {};
    return companion_->result(run.sequence);
}

// 由宿主业务线程按同一顺序推进，回合完成回执交还给当前入口。
// 步骤：推进服务及收件 → 如有失败先通知入口 → 推进主会话并取出首次完成回执。
std::optional<CompletedTurn> Application::advance(void (*on_service_failure)()) {
    if (advance_plugins() == runtime::RunResult::failed && on_service_failure) on_service_failure();
    return conversation_.advance();
}

// 在宿主线程上推进子会话和插件，主会话的调用方仍拥有其结算回执。
// 步骤：复核原工具范围 → 推进子会话与插件 → 处理排队对话和信箱。
runtime::RunResult Application::advance_plugins() {
    if (room_.walking()) room_.advance_move(tool_clock_());
    if (main_messages_) main_messages_->flush();
    collect_tool_registration();
    advance_verification();
    if (!conversation_.busy()) companion_exchange_tools_.reset();
    if (!session_.accepting()) subagents_->stop();
    subagents_->advance();
    if (companion_ && !companion_->closed()) {
        if (!session_.accepting()) companion_->close();
        companion_->advance();
    }
    const auto plugins = plugins_.advance();
    for (std::size_t left = captured_->pending.size(); left; --left) {
        auto notice = std::move(captured_->pending.front());
        captured_->pending.pop_front();
        notify_transition(plugins_,run_log_.get(),notice);
    }
    if (const auto dropped = std::exchange(captured_->dropped,0); dropped && run_log_)
        run_log_->append("hook.observations_dropped",{{"point",DFY_V2_TRANSITION_EVENT_CAPTURED},{"count",dropped}});
    dispatch_event(plugins_,interactions_,run_log_.get());
    interactions_.advance();
    advance_dialogue_queue();
    if (main_messages_) {
        main_messages_->advance_letters();
        main_messages_->advance_delegations();
    }
    const auto mail = mailbox_intake_.advance();
    if (main_messages_) main_messages_->review_idle_task(mail==MailboxIntakeResult::idle && !conversation_.busy() &&
        conversation_.accepting() && conversation_.display().queue.empty());
    return mail == MailboxIntakeResult::rejected ? runtime::RunResult::failed : plugins;
}

// 等两段会话的工作真正退出后再关闭共享插件。
// 步骤：核对主会话收尾 → 关闭陪伴会话或等待 → 关闭原管理器。
plugins::ShutdownResult Application::close_plugins() noexcept {
    if (!conversation_.closed()) return plugins::ShutdownResult::busy;
    if (main_messages_ && !main_messages_->close_reflection()) return plugins::ShutdownResult::pending;
    subagents_->stop();
    if (!subagents_->empty()) return plugins::ShutdownResult::pending;
    if (companion_ && !companion_->closed()) {
        try { companion_->close(); } catch (...) { return plugins::ShutdownResult::failed; }
        if (!companion_->closed()) return plugins::ShutdownResult::pending;
    }
    tool_registration_.reset();
    companion_exchange_tools_.reset();
    plugins_.close();
    return plugins_.close_status();
}
}
