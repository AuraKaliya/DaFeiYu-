#include "host.hpp"
#include "software_log.hpp"
#include "message_store.hpp"
#include "main_messages.hpp"
#include "mailbox_view.hpp"
#include "plugin_directory.hpp"
#include "protocol.hpp"
#include <dafeiyu/digest.hpp>
#include <dafeiyu/utf8.hpp>
#include <algorithm>
#include <cstdio>
#include <random>
#include <utility>

namespace dfy::management {
namespace {
constexpr auto interval = std::chrono::milliseconds(5);
constexpr std::size_t command_limit = 16;

// 以稳定的原实例和用户原话建立跨连接可比较的载荷。
nlohmann::json envelope(const DialogueCommand& command) {
    const auto route = command.action==DialogueAction::send ? "send" : command.action==DialogueAction::append ? "append" : "enqueue";
    auto value = app::user_envelope(route,command.text,command.instance,command.target,command.source_utc_ms);
    if (!command.resume_task.empty()) {
        value["resumeTask"] = command.resume_task;
        value["ownerOnly"] = true;
    }
    return value;
}

// 入库前按后台已发布的目标和容量核验新文字，实际交付仍复核原运行。
// 步骤：核对原实例与回合 → 按去向核对当前状态 → 检查条数及剩余字节。
std::optional<DialogueCommandState> input_refusal(const DialogueCommand& command, const std::string& instance,
    const app::ConversationDisplay& display) {
    using State = DialogueCommandState;
    if (command.action==DialogueAction::send) return {};
    if (command.instance!=instance || display.turns.empty() || display.turns.back().run!=command.target) return State::stale;
    if (command.action==DialogueAction::enqueue) {
        if (!app::dialogue_queue_fits(display.queue,command.text.size())) return State::full;
        return {};
    }

    const auto& turn = display.turns.back();
    if (turn.result!=runtime::OperationState::pending || turn.exit!=runtime::OperationState::pending) return State::stale;
    if (!turn.accepts_input) return State::unavailable;
    std::size_t bytes = command.text.size();
    for (const auto& input : turn.inputs) bytes += input.text.size();
    if (turn.inputs.size()>=agent::turn_input_count_limit || bytes>agent::turn_input_byte_limit) return State::full;
    return {};
}

// 将持久投递回执映射回旧窗口的命令语义，待发号与持久消息号各自保留。
DialogueReceipt stored_receipt(DialogueReceipt original, DialogueAction action, const nlohmann::json& result) {
    using State = DialogueCommandState;
    const auto& label = result.at("state");
    if (label=="accepted" || label=="queued" || label=="waiting" || label=="submitted") original.state = State::accepted;
    else if (label=="pending" || label=="dispatching") original.state = State::queued;
    else if (label=="full" || label=="limit") original.state = State::full;
    else if (label=="stale" || label=="closed" || label=="removed") original.state = State::stale;
    else if (label=="unknown" || label=="unavailable") original.state = State::unavailable;
    else original.state = State::rejected;
    if (result.contains("session"))
        original.run = {std::stoull(result.at("session").get<std::string>()),std::stoull(result.at("turn").get<std::string>())};
    if (action==DialogueAction::enqueue) original.run.sequence = 0;
    if (result.contains("nativeMessage")) original.message = std::stoull(result.at("nativeMessage").get<std::string>());
    return original;
}

// 依受信页面提供的回合或消息身份，在业务线程执行一次对话操作。
// 步骤：发送或排队交给应用 → 按原待发消息恢复或移除 → 对原回合提交停止或清空。
DialogueReceipt apply_dialogue(app::Application& application, const DialogueCommand& command) {
    using State = DialogueCommandState;
    if (command.stored)
        return stored_receipt({command.id,State::queued,command.target,0,command.stored},command.action,
            application.main_messages()->deliver({"desktop",command.submission,command.stored},envelope(command),command.stored_utc_ms));
    if (command.action == DialogueAction::send) {
        const auto result = application.submit_dialogue(command.text);
        return {command.id,State::accepted,{result.session,result.turn}};
    }

    auto& conversation = application.conversation();
    if (command.action == DialogueAction::append) {
        const auto receipt = application.append_dialogue(command.target,command.text);
        State state = State::rejected;
        switch (receipt.state) {
        case agent::InputAdmission::accepted: state = State::accepted; break;
        case agent::InputAdmission::closed: state = State::stale; break;
        case agent::InputAdmission::full: state = State::full; break;
        case agent::InputAdmission::unavailable: state = State::unavailable; break;
        case agent::InputAdmission::rejected: break;
        }
        return {command.id,state,command.target,receipt.message};
    }
    if (command.action == DialogueAction::enqueue) {
        const auto receipt = application.enqueue_dialogue(command.target,command.text);
        State state = State::rejected;
        switch (receipt.state) {
        case app::QueueAdmission::accepted: state = State::accepted; break;
        case app::QueueAdmission::full: state = State::full; break;
        case app::QueueAdmission::stale: state = State::stale; break;
        case app::QueueAdmission::rejected: break;
        }
        return {command.id,state,{command.target.session,0},receipt.message};
    }
    if (command.action == DialogueAction::remove || command.action == DialogueAction::resume) {
        const bool matched = command.target.session == conversation.id() && (command.action == DialogueAction::remove
            ? application.remove_queued_dialogue(command.message) : application.resume_dialogue_queue(command.message));
        return {command.id,matched ? State::accepted : State::stale,command.target,command.message};
    }
    const auto& turns = conversation.display().turns;
    if (turns.empty() || turns.back().run != command.target) return {command.id,State::stale,command.target};
    if (command.action == DialogueAction::cancel) {
        const auto current = application.run_status(command.target);
        if (!current || !conversation.cancel()) return {command.id,State::stale,command.target};
    } else {
        if (conversation.busy()) return {command.id,State::busy,command.target};
        conversation.clear();
    }
    return {command.id,State::accepted,command.target};
}

}

// 先等待会话退出，再推进原插件停止及回收边界。
// 步骤：关闭会话接纳 → 等待实际退出 → 有界推进插件关闭并检查结果。
void Host::shutdown(app::Application& application) {
    auto& conversation = application.conversation();
    const auto current = conversation.status();
    const auto run = current && current->exit==runtime::OperationState::pending ? agent::RunId{current->session,current->turn} : agent::RunId{};
    set_stop_phase(StopPhase::conversation,run);
    conversation.close();
    while (!conversation.closed()) {
        application.advance();
        std::this_thread::sleep_for(interval);
    }

    set_stop_phase(StopPhase::plugins);
    const auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(5);
    auto result = application.close_plugins();
    while (result != plugins::ShutdownResult::closed) {
        if (result == plugins::ShutdownResult::failed || std::chrono::steady_clock::now() >= deadline ||
            application.advance_plugins() == runtime::RunResult::failed)
            throw std::runtime_error("UI: plugin shutdown incomplete");
        std::this_thread::sleep_for(interval);
        result = application.close_plugins();
    }
    if (application.main_messages()) application.main_messages()->finish();
    set_stop_phase(StopPhase::complete);
}

// 将创建和推进入口移交新业务线程，线程的寿命短于快照存储。
Host::Host(Open open, Drive drive, app::SoftwareLog* software, std::shared_ptr<app::MessageStore> messages, std::string instance,
    app::ToneRecallOptions tone_recall)
    : messages_(messages), instance_(std::move(instance)), software_(software),chat_log_(software,instance_,messages_ ? std::string_view(messages_->conversation()) : std::string_view{}),terminal_(messages_ ? &chat_log_ : nullptr),
      worker_([this,open=std::move(open),drive=std::move(drive),archive=std::move(messages),recall=std::move(tone_recall)](std::stop_token stop) mutable {
        run(stop,open,drive,archive,std::move(recall));
      }) {}

// 在状态锁内核对本次请求的订阅，档案由宿主持有至所有调用结束。
const app::MessageHistoryReader* Host::subscribed_messages(const std::string& client, bool subscribe) const {
    if (!messages_) throw std::invalid_argument("messages: storage unavailable");
    std::lock_guard lock(mutex_);
    const auto owner = clients_.find(client);
    if (owner==clients_.end()) return nullptr;
    if (subscribe) owner->second.subscribed = true;
    return owner->second.subscribed ? messages_.get() : nullptr;
}

// 原窗口须订阅当前档案，关闭期间拒绝新的头像保存。
// 步骤：核对身份与协议形状 → 条件读取或保存 → 返回原请求与当前档案身份。
nlohmann::json Host::avatar(const std::string& client,const nlohmann::json& request) const {
    const bool save=request.at("type")=="avatar.save";
    if (!subscribed_messages(client,false) || request.at("conversation")!=messages_->conversation() ||
        request.at("instance")!=instance_ || (save && worker_.get_stop_token().stop_requested()))
        throw std::invalid_argument("avatar: profile unavailable");
    if (request.size()!=(save ? 7u : 5u+request.contains("revision"))+request.contains("owner"))
        throw std::invalid_argument("avatar: invalid request");
    std::int64_t revision=-1;
    if (request.contains("revision")) {
        const auto raw=management_number(request.at("revision"));
        if (raw>INT64_MAX) throw std::invalid_argument("avatar: invalid revision");
        revision=static_cast<std::int64_t>(raw);
    }
    const auto owner=request.value("owner",std::string{"user"});
    auto result=messages_->avatar(owner,revision,save ? &request.at("pixels").get_ref<const std::string&>() : nullptr);
    result.update({{"version","1"},{"event","avatar.result"},{"owner",owner},{"request",request.at("request")},
        {"instance",instance_},{"conversation",messages_->conversation()}});
    return result;
}
// 在状态锁以外采样档案，其他窗口可继续读取本体快照。
std::optional<std::int64_t> Host::message_watermark(const std::string& client) const {
    if (!messages_) return {};
    const auto* archive = subscribed_messages(client,false);
    return archive ? std::optional(archive->watermark()) : std::nullopt;
}

// 在通知业务线程前固定本次停止是否源自显式退出。
void Host::close(bool explicit_request) noexcept {
    if (explicit_request) explicit_stop_ = true;
    worker_.request_stop();
    std::lock_guard lock(mutex_);
    for (auto& op : plugin_operations_) if (op->state=="queued") { op->state="unavailable"; op->effect="notApplied"; }
    queued_plugins_ = 0;
}

// 复制最近发布的阶段、开始点和等待对象。
StopProgress Host::stop_progress() const {
    std::lock_guard lock(mutex_);
    return progress_;
}

// 按实际业务边界发布等待对象，并记录上一个阶段结束时的原回合和耗时。
// 步骤：原子替换阶段快照 → 结算原阶段 → 登记新的等待对象。
void Host::set_stop_phase(StopPhase phase, agent::RunId run) {
    const auto now = std::chrono::steady_clock::now();
    StopProgress previous;
    {
        std::lock_guard lock(mutex_);
        previous = std::exchange(progress_,StopProgress{phase,run,now});
    }
    if (!software_) return;
    const auto event = [](StopPhase item) { return item==StopPhase::conversation ? app::SoftwareEvent::conversation_drain : app::SoftwareEvent::plugins_drain; };
    if (previous.phase==StopPhase::conversation || previous.phase==StopPhase::plugins) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now-previous.since).count();
        software_->record(event(previous.phase),phase==StopPhase::failed ? app::SoftwareResult::failed : app::SoftwareResult::ok,
            {.shutdown=explicit_stop_.load(),.duration_ms=elapsed,.session=previous.run.session,.turn=previous.run.sequence});
    }
    if (phase==StopPhase::conversation || phase==StopPhase::plugins)
        software_->record(event(phase),app::SoftwareResult::started,{.shutdown=explicit_stop_.load(),.session=run.session,.turn=run.sequence});
}

// 返回脱离业务对象寿命的当前值。
std::optional<app::RunStatusSnapshot> Host::snapshot() const {
    std::lock_guard lock(mutex_);
    return snapshot_;
}

// 读取最近的本体位置，查询不驱动原生房间。
std::optional<RoomLocation> Host::room_location() const {
    std::lock_guard lock(mutex_);
    return room_location_;
}

// 给连接生成跨进程重启可区分的身份，回收长时间未访问的观察者名额。
// 步骤：生成随机身份 → 核对客户端容量与空闲时间 → 登记独立水位。
std::string Host::open_client() {
    std::random_device random;
    std::string id = "client";
    for (unsigned part=0; part<4; ++part) id += "-"+std::to_string(random());
    std::lock_guard lock(mutex_);
    if (clients_.size()>=33) {
        const auto stale = std::chrono::steady_clock::now()-std::chrono::minutes(5);
        std::erase_if(clients_,[&](const auto& entry) {
            if (entry.first.empty() || entry.second.seen>=stale) return false;
            terminal_.disconnect(entry.first);
            return true;
        });
    }
    if (clients_.size()>=33 || !clients_.try_emplace(id).second) throw std::runtime_error("management: client unavailable");
    return id;
}

// 关闭远端观察者身份，保留未完成命令的宿主责任。
void Host::close_client(const std::string& client) {
    std::lock_guard lock(mutex_);
    terminal_.disconnect(client);
    if (!client.empty()) clients_.erase(client);
}

// 只续期仍有效的远端观察身份，空值保留给进程内适配器。
bool Host::visit_client(const std::string& client) {
    std::lock_guard lock(mutex_);
    const auto found = clients_.find(client);
    if (client.empty() || found == clients_.end()) return false;
    found->second.seen = std::chrono::steady_clock::now();
    return true;
}

// 窗口命令只固定与持久消息的关联，每次查询读取已经提交的实际状态。
DialogueReceipt Host::current_receipt(const CommandRecord& record) const {
    if (!record.receipt.stored) return record.receipt;
    return stored_receipt(record.receipt,record.action,messages_->receipt(record.receipt.stored));
}

// 返回共享快照，原回执受客户端身份与独立水位约束。
// 步骤：核对客户端 → 复制快照及原命令身份 → 在状态锁外查持久回执。
DialogueView Host::dialogue(std::uint64_t command, const std::string& client) const {
    std::unique_lock lock(mutex_);
    const auto owner = clients_.find(client);
    if (owner == clients_.end()) return {};
    owner->second.seen = std::chrono::steady_clock::now();
    DialogueView view{display_,owner->second.latest,can_submit_ && !exited_ && !worker_.get_stop_token().stop_requested(),{}};
    if (command && command <= owner->second.latest) {
        const auto& commands = owner->second.commands;
        const auto record = std::ranges::find_if(commands,[&](const auto& item) { return item.receipt.command==command; });
        if (record==commands.end()) {
            view.receipt = DialogueReceipt{command,DialogueCommandState::expired,{}};
        } else {
            const auto original = *record;
            lock.unlock();
            view.receipt = current_receipt(original);
        }
    }
    return view;
}

// 签收页面命令并保留原目标，只有业务线程可以改变会话。
// 步骤：校验参数 → 复用原身份或报告冲突 → 核对槽位及忙碌状态 → 登记待交付命令。
DialogueReceipt Host::submit_dialogue(DialogueCommand command) {
    using State = DialogueCommandState;
    const bool with_text = command.action == DialogueAction::send || command.action == DialogueAction::enqueue || command.action == DialogueAction::append;
    const auto route = command.action==DialogueAction::send ? "send" : command.action==DialogueAction::enqueue ? "enqueue" : "append";
    // 在参数签名计算之外沿用原提交号，保持旧客户端的幂等比较规则。
    const auto record_input = [&](app::ChatEvent event,State state,std::int64_t stored=0) {
        if (!software_ || !messages_ || !with_text) return;
        const auto submission = command.submission.empty() ? (command.client.empty() ? instance_ : command.client)+"/"+std::to_string(command.id) : command.submission;
        chat_log_.input(event,"desktop",submission,stored,route,dialogue_state(state));
    };
    const auto refuse = [&](State state,agent::RunId target={},std::int64_t prior=0) {
        record_input(app::ChatEvent::refused,state,prior);
        return DialogueReceipt{command.id,state,target};
    };
    const bool by_message = command.action == DialogueAction::resume || command.action == DialogueAction::remove;
    const bool target_valid = command.action == DialogueAction::send ? command.target == agent::RunId{} :
        command.target.session && (by_message ? !command.target.sequence : command.target.sequence != 0);
    if (!command.id || !target_valid || by_message != (command.message != 0) ||
        (!command.resume_task.empty() && (!messages_ || command.action!=DialogueAction::send ||
            command.submission.empty() || command.resume_task.size()>57)) ||
        (with_text ? command.text.size() > app::dialogue_text_limit || command.text.find_first_not_of(" \t\r\n") == std::string::npos ||
            !runtime::valid_utf8(command.text) : !command.text.empty()))
        return refuse(State::rejected);
    auto fingerprint = with_text ? platform::sha256(command.text) : std::string{};
    if (!command.submission.empty()) {
        nlohmann::json identity{fingerprint,command.submission,command.instance};
        if (command.source_utc_ms) identity.push_back(*command.source_utc_ms);
        if (!command.resume_task.empty()) identity.push_back(command.resume_task);
        fingerprint = platform::sha256(identity.dump());
    }

    std::unique_lock lock(mutex_);
    const auto owner = clients_.find(command.client);
    if (owner == clients_.end()) return refuse(State::unavailable);
    owner->second.seen = std::chrono::steady_clock::now();
    auto& commands = owner->second.commands;
    if (command.id <= owner->second.latest) {
        const auto record = std::ranges::find_if(commands,[&](const auto& item) { return item.receipt.command==command.id; });
        if (record == commands.end()) return refuse(State::expired);
        if (record->action != command.action || record->target != command.target || record->message != command.message ||
            record->fingerprint != fingerprint)
            return refuse(State::conflict,{},record->receipt.stored);
        const auto original = *record;
        lock.unlock();
        const auto previous = current_receipt(original);
        if (previous.stored) record_input(app::ChatEvent::reused,previous.state,previous.stored);
        else record_input(app::ChatEvent::refused,previous.state);
        return previous;
    }
    if (!display_ || exited_ || worker_.get_stop_token().stop_requested()) return refuse(State::unavailable);

    auto& slot = command.action == DialogueAction::cancel ? stop_command_ : pending_;
    const bool work_control = messages_ && command.resume_task.empty() && command.text.starts_with("/work ");
    const bool needs_idle = (command.action == DialogueAction::send && !work_control) || command.action == DialogueAction::clear;
    bool available = !slot && (!needs_idle || can_submit_);
    DialogueReceipt receipt{command.id,available ? State::queued : State::busy,command.target};
    if (messages_ && with_text) {
        if (command.submission.empty()) command.submission = (command.client.empty() ? instance_ : command.client)+"/"+std::to_string(command.id);
        if (command.instance.empty()) command.instance = instance_;
        const auto original = envelope(command);
        std::string_view operation="lookup";
        try {
            if (const auto prior = messages_->find("desktop",command.submission)) {
                if (prior->envelope!=original) return refuse(State::conflict,{},prior->id);
                receipt.stored = prior->id;
                receipt = stored_receipt(receipt,command.action,prior->receipt);
                chat_log_.input(app::ChatEvent::reused,"desktop",command.submission,prior->id,route,prior->receipt.at("state").get_ref<const std::string&>());
                available = false;
            } else if (available) {
                if (const auto refused = input_refusal(command,instance_,*display_)) {
                    receipt.state = *refused;
                    available = false;
                } else {
                    operation="insert";
                    const auto accepted = messages_->put("desktop",command.submission,original,{{"state","pending"}});
                    command.stored = receipt.stored = accepted.message.id;
                    command.stored_utc_ms = accepted.message.utc_ms;
                    chat_log_.input(accepted.created ? app::ChatEvent::stored : app::ChatEvent::reused,"desktop",command.submission,receipt.stored,route,"pending");
                }
            }
        } catch (const std::invalid_argument&) {
            return refuse(State::rejected,command.target);
        } catch (const std::runtime_error& error) {
            chat_log_.write_result(app::ChatEvent::write_failed,{"desktop",command.submission},operation,"unavailable",&error);
            if (software_) software_->record(app::SoftwareEvent::message_storage,app::SoftwareResult::failed);
            record_input(app::ChatEvent::uncertain,State::unavailable);
            return {command.id,State::unavailable,command.target};
        }
    }
    if (!receipt.stored && !available) record_input(app::ChatEvent::refused,receipt.state);
    commands.push_back({receipt,command.action,command.target,command.message,std::move(fingerprint)});
    owner->second.latest = command.id;
    if (available) {
        slot.emplace(std::move(command));
        can_submit_ = false;
    }
    if (commands.size() > command_limit) {
        // 暂未交付的命令必须能在同一身份写回确认。
        const auto oldest = std::ranges::find_if(commands,[](const auto& item) { return item.receipt.state != State::queued; });
        commands.erase(oldest==commands.end() ? commands.begin() : oldest);
    }
    return receipt;
}

// 由唯一推进 Application 的线程交付命令，回执写回前保留对应槽位。
// 步骤：取走参数并保留占位 → 执行业务命令 → 写回同号结果并归还槽位。
void Host::advance_dialogue(app::Application& application, std::optional<DialogueCommand>& slot) {
    std::optional<DialogueCommand> command;
    {
        std::lock_guard lock(mutex_);
        if (!slot) return;
        command.emplace(std::move(*slot));
    }

    DialogueReceipt receipt{command->id,DialogueCommandState::rejected,command->target};
    try {
        receipt = apply_dialogue(application,*command);
    } catch (const std::exception&) {
        if (command->stored) {
            receipt = {command->id,DialogueCommandState::unavailable,command->target,0,command->stored};
            application.main_messages()->storage_failed();
        }
        // 拒绝回执只交付类别，异常正文可能包括宿主内部数据。
    }
    std::lock_guard lock(mutex_);
    if (const auto owner = clients_.find(command->client); owner!=clients_.end()) {
        auto& commands = owner->second.commands;
        const auto record = std::ranges::find_if(commands,[&](const auto& item) { return item.receipt.command==command->id; });
        if (record!=commands.end()) record->receipt = receipt;
    }
    slot.reset();
}

// 在管理线程借用已发布的不可变目录与回执，不调用业务收件方。
std::shared_ptr<const app::MailboxView> Host::mailboxes() const {
    std::lock_guard lock(mutex_);
    return mailboxes_;
}

// 在观察线程复制已发布的目录指针，目录读取没有插件调用权。
std::shared_ptr<const PluginDirectory> Host::packages() const {
    std::lock_guard lock(mutex_);
    return packages_;
}

// 在短锁内核对窗口、启动和退出状态，文件操作只持有设置自身的锁。
std::shared_ptr<app::HostSettings> Host::settings(const std::string& client, bool writing) const {
    std::lock_guard lock(mutex_);
    if (client.empty() || !clients_.contains(client)) throw std::invalid_argument("settings: management client required");
    if (writing && (exited_ || worker_.get_stop_token().stop_requested())) return {};
    return settings_;
}

// 只在业务线程拥有和使用应用服务。
// 步骤：创建应用 → 推进原工作并发布快照 → 有序关闭并报告退出。
void Host::run(std::stop_token stop, const Open& open, const Drive& drive,
    const std::shared_ptr<app::MessageStore>& archive, app::ToneRecallOptions tone_recall) noexcept {
    try {
        const auto application = open();
        {
            std::lock_guard lock(mutex_);
            settings_ = application->host_settings();
        }
        if (archive) {
            application->bind_messages(archive,instance_,software_,std::move(tone_recall));
            application->main_messages()->on_reply([this](const std::string& text) { terminal_.published(text); });
        }
        auto& conversation = application->conversation();
        const auto layout = application->room().layout();
        std::shared_ptr<const app::ConversationDisplay> display;
        std::shared_ptr<const app::MailboxView> mailboxes;
        std::shared_ptr<const PluginDirectory> packages;
        while (!stop.stop_requested()) {
            if (drive) drive(*application);
            terminal_.advance(*application);
            advance_dialogue(*application,stop_command_);
            advance_dialogue(*application,pending_);
            auto result = application->advance([] { std::fputs("A plugin notification failed.\n",stderr); });
            if (result) terminal_.completed(*result,bool(messages_));

            const auto snapshot = application->run_status();
            const auto self = application->room().self(layout.room);
            std::optional<RoomLocation> location;
            if (self) {
                const auto place = std::ranges::find(layout.places,self->place,&app::KnownPlace::id);
                if (place != layout.places.end()) location = RoomLocation{*self,layout.version,layout.name,place->name};
            }
            const auto& visible = conversation.display();
            if (!display || display->revision != visible.revision) display = std::make_shared<const app::ConversationDisplay>(visible);
            try { mailboxes = app::sample_mailboxes(*application,mailboxes); }
            catch (const std::exception&) { mailboxes.reset(); }
            advance_plugin_actions(application->plugins(),packages);
            {
                std::lock_guard lock(mutex_);
                snapshot_ = snapshot;
                room_location_ = location;
                mailboxes_ = mailboxes;
                display_ = display;
                can_submit_ = conversation.accepting() && !conversation.busy() && !pending_ && !stop_command_ &&
                    (visible.queue.empty() || visible.queue_paused);
            }
            std::this_thread::sleep_for(interval);
        }
        shutdown(*application);
    } catch (const std::exception& error) { failed_ = true; set_stop_phase(StopPhase::failed); std::fprintf(stderr,"UI application host: %s\n",error.what()); }
    catch (...) { failed_ = true; set_stop_phase(StopPhase::failed); }
    exited_ = true;
}
}
