#include "chat_log.hpp"
#include "message_store.hpp"

namespace dfy::app {
using Json = nlohmann::json;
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
    } catch (...) { log_=nullptr; }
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
void ChatLog::admission(const MessageStore& store,std::int64_t message,const Json& receipt) const noexcept {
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
        emit(state=="unknown" || state=="pending" ? ChatEvent::uncertain : ChatEvent::admission,origin(store,message),std::move(content),fields);
    } catch (...) {}
}
}
