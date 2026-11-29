#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace dfy::app {
struct StoredMessage {
    std::int64_t id, revision, utc_ms;
    std::string source, submission;
    nlohmann::json envelope, receipt;
};
struct MessageAdmission { StoredMessage message; bool created; };
struct MessagePage { std::vector<StoredMessage> records; bool more = false; std::int64_t watermark = 0; };
enum class MessagePageOrder { older, newer, revisions };

// 已订阅的窗口借用这组只读查询，档案寿命由管理宿主持有。
class MessageHistoryReader {
  public:
    // 返回本档案稳定的逻辑会话号。
    virtual const std::string& conversation() const noexcept = 0;
    // 按来源和原提交号核对正文与最新回执。
    virtual std::optional<StoredMessage> find(std::string_view source, std::string_view submission) const = 0;
    // 返回最后一份已提交回执的序号。
    virtual std::int64_t watermark() const = 0;
    // 在固定修订边界内读取消息历史或变化。
    virtual MessagePage read_page(MessagePageOrder order, std::int64_t cursor, std::int64_t through, unsigned limit) const = 0;
    // 既有调用按历史倒序或回执修订选择原有分页方向。
    MessagePage page(bool history, std::int64_t cursor, std::int64_t through, unsigned limit) const {
        return read_page(history ? MessagePageOrder::older : MessagePageOrder::revisions,cursor,through,limit);
    }
    // 返回聊天窗口可见的近期任务卡。
    virtual nlohmann::json recent_tasks() const = 0;
  protected:
    // 读口借用底层档案，由其所有者销毁。
    ~MessageHistoryReader() = default;
};

// 管理宿主按稳定提交号接纳聊天命令并跟踪真实结果。
class DialogueJournal : public MessageHistoryReader {
  public:
    // 原子保存原话和初始回执。
    virtual MessageAdmission put(std::string_view source, std::string_view submission,
        const nlohmann::json& envelope, const nlohmann::json& receipt) = 0;
    // 轮询只读取对应消息的最新回执。
    virtual nlohmann::json receipt(std::int64_t message) const = 0;
  protected:
    // 写入接口与读口共用档案所有者。
    ~DialogueJournal() = default;
};
}
