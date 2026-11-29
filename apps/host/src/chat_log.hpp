#pragma once
#include "software_log.hpp"
#include <dafeiyu/run_identity.hpp>
#include <array>
#include <nlohmann/json.hpp>

namespace dfy::app {
class MessageStore;
struct StoredMessage;
// 用户提交的持久身份，消息号为零表示本次尚无可引用的原件。
struct ChatOrigin { std::string source, submission; std::int64_t message = 0; };
enum class ChatEvent { stored, reused, refused, admission, uncertain, settled, committed, reuse_reply, pending, unverified, notification_failed,
    write_failed, write_pending, write_repaired, restored, restore_unconfirmed, count };

// 只登记主聊天渠道事实，诊断故障不改变消息的接纳与写盘。
class ChatLog {
  public:
    // 为共享的软件日志登记本渠道的事件，未配置写口时关闭。
    ChatLog(SoftwareLog* log, const std::string& instance,std::string_view conversation) noexcept;
    // 记录打开或迁移失败的阶段与类别，成功升级带已核实的档案身份。
    static void database(SoftwareLog* log,std::string_view stage,std::string_view reason,std::int64_t previous,
        int sqlite_code=0,std::string_view conversation={}) noexcept;
    // 在持久原件可读时取回提交身份，存储不可用仍保留消息号。
    ChatOrigin origin(const MessageStore& store, std::int64_t message) const noexcept;
    // 按原提交记录一次入库、重投或入口拒绝，可引用已经存在的原件。
    void input(ChatEvent event, std::string_view source, std::string_view submission, std::int64_t message,
        std::string_view route, std::string_view state) const noexcept;
    // 从业务裁定中区分实际进入的回合、仍在等待的目标及拒绝原因。
    void admission(const ChatOrigin& origin,const nlohmann::json& receipt) const noexcept;
    // 登记某一原件首次受阻的写操作或已经提交的补写，可携带原回复投递号。
    void write_result(ChatEvent event,const ChatOrigin& origin,std::string_view operation,std::string_view state,const std::runtime_error* error,
        std::string_view delivery={},std::int64_t channel_message=0) const noexcept;
    // 按旧持久回执记录新实例实际重建的责任或仍未知的实效。
    void recovery(const StoredMessage& previous,std::string_view disposition) const noexcept;
    // 分别记录回合结算状态、输出去向及原回合身份。
    void settled(const ChatOrigin& origin,agent::RunId run,std::string_view state,std::string_view disposition) const noexcept;
    // 渠道提交、同文复用及补写使用同一投递身份；已写入时携带真实渠道消息号。
    void delivery(ChatEvent event,const ChatOrigin& origin,agent::RunId run,std::string_view key,
        std::string_view state,std::int64_t channel_message=0) const noexcept;
  private:
    // 将有界字段和原件身份提交给已登记的写口。
    void emit(ChatEvent event, const ChatOrigin& origin, nlohmann::json content, SoftwareFields fields = {}) const;
    SoftwareLog* log_;
    const std::string& instance_;
    const std::string_view conversation_;
    std::array<std::uint64_t,static_cast<size_t>(ChatEvent::count)> handles_{};
};
}
