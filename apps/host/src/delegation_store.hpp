#pragma once
#include "message_store.hpp"

namespace dfy::app {
struct Delegation {
    std::string ref,package,version,binding,host,generation,goal,phase,effect,detail;
    std::int64_t message = 0;
    bool following = false;
    std::string previous,replacement;
};
// 委托和聊天共用档案身份及事务锁；每份主人原话至多建立一个提案。
class DelegationStore {
  public:
    // 借用同一档案，所有操作在连接的串行事务内裁定。
    explicit DelegationStore(MessageStore& store) : store_(store) {}
    // 按原来信登记不可变提案，重试复用原件，异参拒绝。
    Delegation propose(std::int64_t message,std::string package,std::string version,std::string binding,
        std::string host,std::string generation,std::string goal,std::string replaces={});
    // 仅按当前档案中完整的委托号取件，允许复查已撤回的旧结果。
    Delegation read(const std::string& ref) const;
    // 在调用领域前独占提交派发标记，同一许可只能成功一次。
    bool claim(const Delegation& target);
    // 接收按原工作查证的实效与退出，拒绝已知事实倒退或冲突。
    void observe(const std::string& ref,bool accepted,bool exited,std::string_view effect,std::string_view detail);
    // 撤回继续执行及通知资格，旧工作仍保留原件。
    void withdraw(const std::string& ref);
    // 给推进泵轮转返回下一项需要查证或投递的原工作。
    std::optional<Delegation> next(std::int64_t after) const;
    // 只在渠道已写入原投递后结束通知责任。
    void notified(const std::string& ref);
    // 返回主聊天最近委托的原号、目标与状态。
    nlohmann::json recent() const;
    // 判断档案是否已有可追问的委托。
    bool has_work() const;
  private:
    MessageStore& store_;
};
}
