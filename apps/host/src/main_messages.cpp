#include "main_messages.hpp"
#include "application.hpp"
#include "software_log.hpp"
#include <thread>

namespace dfy::app {
using Json = nlohmann::json;
// 原始目标是幂等比较的一部分，来源时间只在渠道提供时写入。
Json user_envelope(std::string_view route, const std::string& text, const std::string& instance,
    agent::RunId target, std::optional<std::int64_t> source_utc_ms) {
    Json value{{"sender","user"},{"route",route},{"text",text}};
    if (target.session) value["target"] = {{"instance",instance},{"session",std::to_string(target.session)},{"turn",std::to_string(target.sequence)}};
    if (source_utc_ms) value["sourceUtcMs"] = *source_utc_ms;
    return value;
}
// 绑定真实收到的输入和原提交键，新的排队回合及已送模追加各自取得来源。
void MainMessages::bind_parent(agent::RunId run,const ChatOrigin& origin) {
    parent_={run,origin.message};
    parent_origin_=origin;
    parent_receipt_=nullptr;
}
// 以原后台的身份记录失败，存储层错误与 Agent Trace 独立。
void MainMessages::storage_failed() const noexcept {
    if (log_) log_->record(SoftwareEvent::message_storage,SoftwareResult::failed);
}
// 已取得的回执可重试写盘，外部效果不能重放。
void MainMessages::publish(const ChatOrigin& origin,const Json& receipt) {
    if (origin.message && origin.message==parent_origin_.message) parent_receipt_=receipt;
    chat_log_.admission(origin,receipt);
    save_receipt(origin,receipt);
}
// 写盘重试只补记已取得的回执，业务裁定仅在首次发生时登记。
void MainMessages::save_receipt(const ChatOrigin& origin,const Json& receipt) {
    const auto id=origin.message;
    try { store_->update(id,receipt); receipt_saved(id,receipt); }
    catch (const std::runtime_error& error) {
        const bool first=!retry_.contains(id);
        retry_[id] = {origin,receipt};
        if (first) {
            storage_failed();
            chat_log_.write_result(ChatEvent::write_pending,origin,"receipt",receipt.at("state").get_ref<const std::string&>(),&error);
        }
        retry_at_ = std::chrono::steady_clock::now()+std::chrono::milliseconds(250);
    }
}
// 同一原件以最新成功写入的状态解除待补责任，业务接纳次数保持独立。
void MainMessages::receipt_saved(std::int64_t id,const Json& receipt) {
    if (const auto it=retry_.find(id); it!=retry_.end()) {
        chat_log_.write_result(ChatEvent::write_repaired,it->second.origin,"receipt",receipt.at("state").get_ref<const std::string&>(),nullptr);
        retry_.erase(it);
    }
}
// 在有限频率下补写积压的业务结果。
void MainMessages::flush() {
    if (std::chrono::steady_clock::now()<retry_at_) return;
    if (!unsaved_tasks_.empty()) {
        try { persist_task(unsaved_tasks_.front()); unsaved_tasks_.pop_front(); }
        catch (const std::runtime_error&) { retry_at_ = std::chrono::steady_clock::now()+std::chrono::milliseconds(250); }
    }
    if (!pending_.empty() && app_.conversation().accepting()) {
        const auto& display = app_.conversation().display();
        if (pending_.begin()->second.envelope.at("route")!="send" || (!app_.conversation().busy() && (display.queue.empty() || display.queue_paused))) {
            auto item = pending_.extract(pending_.begin());
            const auto& pending=item.mapped();
            dispatch(pending.origin,pending.envelope,pending.stored_utc_ms,pending.write_failed);
        }
    }
    if (!replies_.empty()) {
        const auto first = replies_.begin();
        try { commit_reply(first->second.value,first->second.origin); replies_.erase(first); }
        catch (const std::runtime_error&) { retry_at_ = std::chrono::steady_clock::now()+std::chrono::milliseconds(250); }
    }
    if (retry_.empty()) return;
    const auto pending=retry_.begin()->second;
    save_receipt(pending.origin,pending.value);
}
// 从正式入口沿用已知提交键，旧调用者从同一持久消息取得来源。
Json MainMessages::deliver(std::int64_t id,const Json& envelope,std::int64_t stored_utc_ms) {
    return deliver(chat_log_.origin(*store_,id),envelope,stored_utc_ms);
}
// 使用渠道已取得的原提交键进入首次业务交付。
Json MainMessages::deliver(const ChatOrigin& origin,const Json& envelope,std::int64_t stored_utc_ms) {
    return dispatch(origin,envelope,stored_utc_ms,false);
}
// 先提交正在交付标记，再依据实际应用回执记录接纳、排队或原回合收件。
// 步骤：固定交付边界 → 核对原实例 → 调用对应入口 → 以同一消息号记录实际结果。
Json MainMessages::dispatch(const ChatOrigin& origin,const Json& envelope,std::int64_t stored_utc_ms,bool retrying) {
    const auto id=origin.message;
    Json result{{"state","dispatching"},{"instance",instance_}};
    try { store_->update(id,result); }
    catch (const std::runtime_error& error) {
        pending_[id] = {envelope,stored_utc_ms,origin,true};
        if (!retrying) {
            chat_log_.write_result(ChatEvent::write_pending,origin,"dispatch","pending",&error);
            storage_failed();
            chat_log_.admission(origin,{{"state","pending"}});
        }
        retry_at_ = std::chrono::steady_clock::now()+std::chrono::milliseconds(250);
        return {{"state","pending"}};
    }
    if (retrying) chat_log_.write_result(ChatEvent::write_repaired,origin,"dispatch","dispatching",nullptr);
    const auto utc = envelope.value("sourceUtcMs",stored_utc_ms);
    auto& text = envelope.at("text").get_ref<const std::string&>();
    agent::RunId run{};
    std::uint64_t native = 0;
    try {
        if (envelope.at("route")=="send") {
            if ((origin.source=="desktop" || origin.source=="terminal") && text.starts_with("/work ") && !envelope.contains("resumeTask")) {
                delegation_command(origin,text);
                result["state"]="accepted";
                publish(origin,result);
                return result;
            }
            const auto task = envelope.find("resumeTask");
            const bool owner_only = task!=envelope.end() && envelope.value("ownerOnly",false);
            if (task!=envelope.end()) {
                const auto& reference = task->get_ref<const std::string&>();
                if (owner_only && !resumed_task_source(reference,id)) {
                    result["state"] = "stale";
                    publish(origin,result);
                    return result;
                }
                incoming_task_ = TaskResume{static_cast<std::uint64_t>(id),reference,owner_only,owner_only && envelope.value("resumeCheck",false)};
            }
            if (memory_capture_topic(text)) incoming_memory_ = id;
            incoming_dialogue_ = id;
            const auto start = app_.submit_dialogue(text,utc,!owner_only,static_cast<std::uint64_t>(id));
            run = {start.session,start.turn};
            bind_parent(run,origin);
            result["state"] = "accepted";
        } else {
            const auto& target = envelope.at("target");
            run = {std::stoull(target.at("session").get<std::string>()),std::stoull(target.at("turn").get<std::string>())};
            if (target.at("instance")!=instance_) result["state"] = "stale";
            else if (envelope.at("route")=="append") {
                const auto received = app_.append_dialogue(run,text,utc,static_cast<std::uint64_t>(id));
                native = received.message;
                if (received.state==agent::InputAdmission::accepted) {
                    appended_[{run.sequence,native}] = origin;
                    // 补充原话可能换题，旧场合的自动提示从这一刻停止装配。
                    tone_context_current_=false;
                    resume_context_current_=false;
                    tone_pending_.reset();
                }
                using State = agent::InputAdmission;
                result["state"] = received.state==State::accepted ? "waiting" : received.state==State::closed ? "stale" :
                    received.state==State::full ? "full" : received.state==State::unavailable ? "unavailable" : "rejected";
            } else {
                const auto queued = app_.enqueue_dialogue(run,text,utc);
                native = queued.message;
                if (queued.state==QueueAdmission::accepted) queued_[native] = origin;
                result["state"] = queued.state==QueueAdmission::accepted ? "queued" : queued.state==QueueAdmission::stale ? "stale" :
                    queued.state==QueueAdmission::full ? "full" : "rejected";
            }
        }
    } catch (const InvalidMemoryRevocation&) {
        result["state"] = "rejected";
        result["reason"] = InvalidMemoryRevocation::reason;
    } catch (const std::logic_error&) { result["state"] = "rejected"; }
    catch (const std::exception&) { result["state"] = "unknown"; }
    incoming_memory_.reset();
    incoming_task_.reset();
    incoming_dialogue_ = 0;
    result.update(Json{{"session",std::to_string(run.session)},{"turn",std::to_string(run.sequence)},{"nativeMessage",std::to_string(native)}});
    publish(origin,result);
    return result;
}
// 终端原话和所选旧任务共同确定一次提交，超时重查沿用原投递结果。
// 步骤：固定原信封 → 核对同号重试和当前回合 → 入库并交付。
void MainMessages::terminal(const std::string& submission, const std::string& text, std::string_view task_reference,bool check_live) {
    auto envelope = user_envelope("send",text,{}, {});
    if (!task_reference.empty()) envelope["resumeTask"] = task_reference;
    if (check_live) {
        if (task_reference.empty()) throw std::invalid_argument("resume: full task reference required");
        envelope["ownerOnly"]=true; envelope["resumeCheck"]=true;
    }
    // 记录每次真实提交的入口结果，已有原件始终引用第一次落库的消息号。
    const auto record = [&](ChatEvent event,std::string_view state,std::int64_t id=0) {
        chat_log_.input(event,"terminal",submission,id,"send",state);
    };
    std::optional<StoredMessage> previous;
    try { previous = store_->find("terminal",submission); }
    catch (const std::runtime_error& error) {
        chat_log_.write_result(ChatEvent::write_failed,{"terminal",submission},"lookup","unavailable",&error);
        record(ChatEvent::uncertain,"unavailable");
        throw;
    }
    if (previous) {
        if (previous->envelope!=envelope) {
            record(ChatEvent::refused,"conflict",previous->id);
            throw std::invalid_argument("messages: submission conflict");
        }
        record(ChatEvent::reused,previous->receipt.at("state").get_ref<const std::string&>(),previous->id);
        if (previous->receipt.at("state")=="accepted") return;
        throw std::runtime_error("dialogue: "+previous->receipt.at("state").get<std::string>());
    }
    const bool control=task_reference.empty() && text.starts_with("/work ");
    if (!app_.conversation().accepting() || (!control && app_.conversation().busy())) {
        record(ChatEvent::refused,"busy");
        throw std::logic_error("session: wait for the current request to finish");
    }
    const auto& queue = app_.conversation().display();
    if (!control && !queue.queue.empty() && !queue.queue_paused) {
        record(ChatEvent::refused,"queue_active");
        throw std::logic_error("dialogue: next message already queued");
    }
    MessageAdmission accepted;
    try { accepted = store_->put("terminal",submission,envelope,{{"state","pending"}}); }
    catch (const std::invalid_argument&) { record(ChatEvent::refused,"rejected"); throw; }
    catch (const std::runtime_error& error) {
        chat_log_.write_result(ChatEvent::write_failed,{"terminal",submission},"insert","unavailable",&error);
        record(ChatEvent::uncertain,"unavailable");
        throw;
    }
    record(accepted.created ? ChatEvent::stored : ChatEvent::reused,accepted.message.receipt.at("state").get_ref<const std::string&>(),accepted.message.id);
    const auto receipt = accepted.created ? deliver({"terminal",submission,accepted.message.id},envelope,accepted.message.utc_ms) : accepted.message.receipt;
    if (receipt.at("state")!="accepted") throw std::runtime_error("dialogue: "+receipt.at("state").get<std::string>());
}

// 只对可证明尚未开始的发送继续投递，原回合的未知实效留给原身份查证。
// 步骤：分批读取待办 → 重建原队列并暂停 → 恢复未交付普通输入 → 结算旧目标或标记待核对。
void MainMessages::restore() {
    std::int64_t after = 0;
    for (;;) {
        std::vector<StoredMessage> rows;
        try { rows=store_->unfinished(after); }
        catch (const std::runtime_error& error) {
            chat_log_.write_result(ChatEvent::write_failed,{},"restore_scan","unavailable",&error);
            throw;
        }
        if (rows.empty()) return;
        for (const auto& row : rows) {
            after = row.id;
            if (row.envelope.value("sender",std::string{})!="user") continue;
            const ChatOrigin origin{row.source,row.submission,row.id};
            const auto& state = row.receipt.at("state");
            if (state=="pending" && row.envelope.at("route")=="send") {
                pending_.emplace(row.id,PendingInput{row.envelope,row.utc_ms,origin,false});
                chat_log_.recovery(row,"ready");
                continue;
            }
            auto receipt = row.receipt;
            if (state=="queued") {
                const auto native = app_.restore_queued_dialogue(row.envelope.at("text").get_ref<const std::string&>(),
                    row.envelope.value("sourceUtcMs",row.utc_ms));
                queued_[native] = origin;
                receipt.update(Json{{"instance",instance_},{"session",std::to_string(app_.conversation().id())},
                    {"turn","0"},{"nativeMessage",std::to_string(native)},{"paused",true}});
            } else receipt["state"] = state=="pending" ? "stale" : "unknown";
            try { store_->update(row.id,receipt); }
            catch (const std::runtime_error& error) {
                chat_log_.write_result(ChatEvent::write_failed,origin,"restore_receipt","unavailable",&error);
                throw;
            }
            chat_log_.recovery(row,state=="queued" ? "paused" : receipt.at("state").get_ref<const std::string&>());
            chat_log_.admission(origin,receipt);
        }
    }
}

// 只等待已经发生的写盘责任，尚未执行的原话已在待办表中。
void MainMessages::finish() {
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while (!retry_.empty() || !replies_.empty() || !unsaved_tasks_.empty()) {
        flush();
        if (std::chrono::steady_clock::now()>=end) throw std::runtime_error("messages: verified results could not be saved");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// 队首的下一轮可能已经发生外部效果，必须在启动前提交这个边界。
std::uint64_t MainMessages::start_queue(std::uint64_t native) {
    if (const auto it = queued_.find(native); it!=queued_.end()) {
        const Json receipt{{"state","dispatching"},{"instance",instance_},{"nativeMessage",std::to_string(native)}};
        try { store_->update(it->second.message,receipt); }
        catch (const std::runtime_error& error) {
            chat_log_.write_result(ChatEvent::write_failed,it->second,"queue_dispatch","paused",&error);
            throw;
        }
        receipt_saved(it->second.message,receipt);
        return static_cast<std::uint64_t>(it->second.message);
    }
    return 0;
}
// 归还等待项，并将后续回答关联到原入队消息。
void MainMessages::started_queue(std::uint64_t native, agent::RunId run) {
    if (auto item = queued_.extract(native); !item.empty()) {
        bind_parent(run,item.mapped());
        publish(item.mapped(),{{"state","accepted"},{"instance",instance_},{"session",std::to_string(run.session)},
            {"turn",std::to_string(run.sequence)},{"nativeMessage",std::to_string(native)}});
    }
}
// 先写移除回执再归还队列映射，存储异常时保留原项。
void MainMessages::remove_queue(std::uint64_t native, bool invalid_memory_reference) {
    if (const auto it = queued_.find(native); it!=queued_.end()) {
        Json receipt{{"state",invalid_memory_reference ? "rejected" : "removed"},{"instance",instance_},{"nativeMessage",std::to_string(native)}};
        if (invalid_memory_reference) receipt["reason"] = InvalidMemoryRevocation::reason;
        try { store_->update(it->second.message,receipt); }
        catch (const std::runtime_error& error) {
            chat_log_.write_result(ChatEvent::write_failed,it->second,"queue_remove","unavailable",&error);
            throw;
        }
        chat_log_.admission(it->second,receipt);
        receipt_saved(it->second.message,receipt);
        queued_.erase(it);
    }
}
// 从会话的原始收件状态读取实际提交步骤，显示窗口裁剪不影响该事实。
// 步骤：按已送模的补充更新回复来源 → 写入已确定的收件结算 → 按原回合交付最终文本。
void MainMessages::observe(agent::RunId run, const std::vector<agent::TurnInput>& inputs, const CompletedTurn* completed) {
    for (const auto& input : inputs) {
        if (input.state==agent::InputState::waiting) continue;
        if (input.state == agent::InputState::submitted && input.message > output_input_) {
            output_input_ = input.message;
            explicit_deliveries_.clear();
        }
        if (auto item = appended_.extract(std::pair{run.sequence,input.message}); !item.empty()) {
            if (input.state == agent::InputState::submitted) bind_parent(run,item.mapped());
            publish(item.mapped(),{{"state",agent::input_state_name(input.state)},{"instance",instance_},{"session",std::to_string(run.session)},
                {"turn",std::to_string(run.sequence)},{"nativeMessage",std::to_string(input.message)},{"modelStep",std::to_string(input.model_step)}});
        }
    }
    if (!completed) return;
    const auto cancelled=completed->status.result==runtime::OperationState::cancelled;
    const auto succeeded=!completed->error && completed->status.result==runtime::OperationState::succeeded;
    const auto has_text=completed->answer.find_first_not_of(" \t\r\n")!=std::string::npos;
    const auto disposition=!completed->user_facing ? "internal" : !succeeded ? "no_answer" : has_text ? "user_text" : "empty";
    chat_log_.settled(parent_.first==run ? parent_origin_ : ChatOrigin{},run,
        cancelled ? "cancelled" : succeeded ? "succeeded" : "failed",disposition);
    if (completed->user_facing && !completed->failure_hint.empty() && parent_.first==run && parent_receipt_.is_object()) {
        parent_receipt_["failureHint"]=completed->failure_hint;
        save_receipt(parent_origin_,parent_receipt_);
    }
    if (completed->user_facing && succeeded && has_text) final_reply(run,completed->answer);
}
}
