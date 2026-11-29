#pragma once
#include "action_origin.hpp"
#include "game_work.hpp"
#include <dafeiyu/log_abi_v2.h>
#include <map>

namespace dfy::mc {
// 对同一插件实例的取箱与交物保留原工作和最近一次已证数量。
class TransferLog {
  public:
    // 向宿主登记取箱及交付的接纳、数量和未决事件。
    void configure(const dfy_v2_log_api* api);
    // 仅订阅相关工作已经过协议校验的原回执。
    void watch(GameWork& work, const ActionOrigin& origin) noexcept;
    // 本次监听结束时清空现场索引，实例级登记供下次监听继续使用。
    void reset() noexcept { pending_.clear(); active_world_.clear(); }
  private:
    using Json = nlohmann::json;
    struct Entry {
        ActionOrigin origin;
        std::string id, generation;
        Json identity, last, basis;
        bool accepted = false, final = false;
    };
    // 提交一行已登记内容，沿用原工作及工具身份。
    void emit(const Entry& entry, const std::string& event, Json fields) const;
    // 按原始响应或退出未明状态处理一次工作，不重复计算接纳。
    void receive(const std::shared_ptr<Entry>& entry, const PartnerReply* reply);
    // 以累计读数更新原工作，完整去向或双边库存已确认后释放索引。
    void snapshot(const std::shared_ptr<Entry>& entry, const Json& result, bool recheck);
    const dfy_v2_log_api* api_ = nullptr;
    std::string active_world_;
    std::map<std::string,dfy_v2_handle> events_;
    std::map<std::pair<std::string,std::string>,std::shared_ptr<Entry>> pending_;
};
}
