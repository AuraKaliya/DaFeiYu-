#include "chat_log.hpp"
#include "message_store.hpp"
#include "message_storage_error.hpp"

namespace dfy::app {
using Json = nlohmann::json;
// 数据库尚未打开时沿宿主实例定位，升级提交成功后才附档案会话与最终版本。
// 步骤：登记初始化事件 → 收集已知版本与错误类别 → 提交软件日志。
void ChatLog::database(SoftwareLog* log,std::string_view stage,std::string_view reason,std::int64_t previous,
    int sqlite_code,std::string_view conversation) noexcept {
    if (!log) return;
    try {
        const bool failed=!reason.empty();
        const Json fields{{"operation","token"},{"reason","token?"},{"sqliteCode","integer?"},{"fromVersion","integer?"},
            {"toVersion","integer?"},{"conversation","text?"}};
        const auto handle=log->define("chat.main",{{"event",failed ? "database.failed" : "database.migrated"},{"version",1},
            {"level",failed ? "error" : "info"},{"meaning",failed ? "主聊天档案初始化失败" : "主聊天旧档案升级已提交"},{"fields",fields}});
        Json content{{"operation",stage}};
        if (previous>=0) content["fromVersion"]=previous;
        if (failed) content["reason"]=reason;
        else { content["conversation"]=conversation; content["toVersion"]=MessageStore::schema_version; }
        if (sqlite_code) content["sqliteCode"]=sqlite_code;
        log->submit(handle,content);
    } catch (...) {}
}
// 按发生事实的边界登记事件，同一进程的多个渠道入口复用同一份定义。
ChatLog::ChatLog(SoftwareLog* log,const std::string& instance,std::string_view conversation) noexcept
    : log_(log),instance_(instance),conversation_(conversation) {
    if (!log_) return;
    try {
        Json fields{{"conversation","text"},{"source","token?"},{"submission","text?"},{"message","integer?"},{"route","token?"},{"state","token"},
            {"targetSession","text?"},{"targetTurn","text?"},{"nativeMessage","text?"},{"modelStep","text?"},{"reason","token?"},{"paused","boolean?"}};
        const auto define = [&](ChatEvent event,const char* name,const char* level,const char* meaning) {
            handles_[static_cast<size_t>(event)] = log_->define("chat.main",{{"event",name},{"version",event<=ChatEvent::uncertain ? 2 : 1},{"level",level},{"meaning",meaning},{"fields",fields}});
        };
        define(ChatEvent::stored,"input.stored","info","原提交已首次写入主聊天");
        define(ChatEvent::reused,"input.reused","info","本次重投复用原件和原回执");
        define(ChatEvent::refused,"input.refused","info","本次提交在进入业务交付前被拒绝");
        define(ChatEvent::admission,"input.admission","info","主聊天对已入库原件的业务裁定");
        define(ChatEvent::uncertain,"input.unconfirmed","warn","主聊天存储或交付结果待核");
        fields={{"conversation","text"},{"source","token?"},{"submission","text?"},{"message","integer?"},{"state","token"},{"disposition","token"}};
        define(ChatEvent::settled,"turn.settled","info","原回合已业务结算及最终文本去向");
        fields.erase("disposition");
        fields.update(Json{{"delivery","text"},{"channelMessage","integer?"}});
        define(ChatEvent::committed,"reply.committed","info","回复首次实际写入主聊天渠道");
        define(ChatEvent::reuse_reply,"reply.reused","info","同文发言复用原投递及当前写入回执");
        define(ChatEvent::pending,"reply.pending","warn","回复写入待补，保留原投递号");
        define(ChatEvent::unverified,"reply.unverified","warn","本次发言缺少经核实的渠道写入回执");
        define(ChatEvent::notification_failed,"reply.notification_failed","warn","渠道已写入，进程内实时通知失败");
        fields={{"conversation","text"},{"source","token?"},{"submission","text?"},{"message","integer?"},{"operation","token"},
            {"state","token"},{"delivery","text?"},{"channelMessage","integer?"},{"reason","token?"},{"sqliteCode","integer?"}};
        define(ChatEvent::write_failed,"storage.failed","error","存储操作失败，沿原身份核对或重试");
        define(ChatEvent::write_pending,"storage.pending","warn","原件写盘受阻，已保留同号补写责任");
        define(ChatEvent::write_repaired,"storage.repaired","info","受阻写口已提交当前回执");
        fields={{"conversation","text"},{"source","token"},{"submission","text"},{"message","integer"},{"route","token"},
            {"fromState","token"},{"disposition","token"},{"priorInstance","text?"},{"priorSession","text?"},{"priorTurn","text?"}};
        define(ChatEvent::restored,"recovery.resolved","info","本次启动已按旧档案恢复待办或结算失效目标");
        define(ChatEvent::restore_unconfirmed,"recovery.unconfirmed","warn","旧投递可能已生效，本次启动将原件标为待核");
    } catch (...) { log_=nullptr; }
}
// 首次等待记录错误类别，补写成功时只报告本次确实提交的状态。
// 步骤：按操作固定状态 → 关联错误或投递身份 → 写入原件事件。
void ChatLog::write_result(ChatEvent event,const ChatOrigin& origin,std::string_view operation,std::string_view state,const std::runtime_error* error,
    std::string_view delivery,std::int64_t channel_message) const noexcept {
    if (!log_) return;
    try {
        Json content{{"operation",operation},{"state",state}};
        if (error) {
            const auto* db=dynamic_cast<const message_db::SqliteError*>(error);
            content["reason"]=db ? message_db::error_category(db->code) : "storage";
            if (db) content["sqliteCode"]=db->code;
        }
        if (!delivery.empty()) content["delivery"]=delivery;
        if (channel_message) content["channelMessage"]=channel_message;
        emit(event,origin,std::move(content));
    } catch (...) {}
}
// 旧实例的运行编号只属于旧回执，新实例的动作从后续业务裁定读取。
// 步骤：保留旧投递边界 → 引用已知旧实例和回合 → 登记本次恢复结果。
void ChatLog::recovery(const StoredMessage& previous,std::string_view disposition) const noexcept {
    if (!log_) return;
    try {
        Json content{{"route",previous.envelope.at("route")},{"fromState",previous.receipt.at("state")},{"disposition",disposition}};
        for (const auto& [key,field] : {std::pair{"instance","priorInstance"},{"session","priorSession"},{"turn","priorTurn"}})
            if (previous.receipt.contains(key)) content[field]=previous.receipt.at(key);
        emit(disposition=="unknown" ? ChatEvent::restore_unconfirmed : ChatEvent::restored,
            {previous.source,previous.submission,previous.id},std::move(content));
    } catch (...) {}
}
// 记录一次业务结算，内部或空白输出也明确说明去向。
void ChatLog::settled(const ChatOrigin& origin,agent::RunId run,std::string_view state,std::string_view disposition) const noexcept {
    if (log_) try {
        emit(ChatEvent::settled,origin,{{"state",state},{"disposition",disposition}},{.session=run.session,.turn=run.sequence});
    } catch (...) {}
}
// 写入已取得的渠道事实，只有带原回执的实写或复用才附渠道消息号。
void ChatLog::delivery(ChatEvent event,const ChatOrigin& origin,agent::RunId run,std::string_view key,
    std::string_view state,std::int64_t channel_message) const noexcept {
    if (log_) try {
        Json content{{"delivery",key},{"state",state}};
        if (channel_message) content["channelMessage"]=channel_message;
        emit(event,origin,std::move(content),{.session=run.session,.turn=run.sequence});
    } catch (...) {}
}
// 读取不可变的原提交键，不触碰用户正文。
ChatOrigin ChatLog::origin(const MessageStore& store,std::int64_t message) const noexcept {
    if (log_ && message) try { return store.chat_origin(message); } catch (...) {}
    return {{},{},message};
}
// 复制已核实的原件身份和运行上下文，只向本进程的有界队列提交。
void ChatLog::emit(ChatEvent event,const ChatOrigin& origin,Json content,SoftwareFields fields) const {
    content["conversation"]=conversation_;
    if (!origin.source.empty()) content["source"]=origin.source;
    if (!origin.submission.empty()) content["submission"]=origin.submission;
    if (origin.message) content["message"]=origin.message;
    fields.instance=instance_;
    log_->submit(handles_[static_cast<size_t>(event)],content,fields);
}
// 登记入口可证实的状态和去向，写日志失败时沿用原业务结果。
void ChatLog::input(ChatEvent event,std::string_view source,std::string_view submission,std::int64_t message,
    std::string_view route,std::string_view state) const noexcept {
    if (log_) try {
        emit(event,{std::string(source),std::string(submission),message},{{"route",route},{"state",state}});
    } catch (...) {}
}
// 从业务回执提取实际入轮或目标回合，排队与待送模使用各自的原号。
void ChatLog::admission(const ChatOrigin& origin,const Json& receipt) const noexcept {
    if (!log_) return;
    try {
        const auto& state=receipt.at("state");
        Json content{{"state",state}};
        SoftwareFields fields;
        if (state=="accepted" || state=="submitted") {
            fields.session=std::stoull(receipt.at("session").get<std::string>());
            fields.turn=std::stoull(receipt.at("turn").get<std::string>());
        } else if (receipt.value("turn",std::string("0"))!="0") {
            content["targetSession"]=receipt.at("session");
            content["targetTurn"]=receipt.at("turn");
        }
        for (const auto key : {"nativeMessage","modelStep","reason","paused"})
            if (receipt.contains(key)) content[key]=receipt.at(key);
        emit(state=="unknown" || state=="pending" ? ChatEvent::uncertain : ChatEvent::admission,origin,std::move(content),fields);
    } catch (...) {}
}
}
