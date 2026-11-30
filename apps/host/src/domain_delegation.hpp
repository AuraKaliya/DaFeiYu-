#pragma once
#include "delegation_store.hpp"
#include <dafeiyu/plugin_manager.hpp>

namespace dfy::app {
// 在当前实例上发现与派发，已派发工作的恢复始终只走按号查询。
class DomainDelegations {
  public:
    // 借用业务线程的插件目录和同一档案，固定宿主进程身份。
    DomainDelegations(plugins::PluginManager& plugins,MessageStore& store,std::string host)
        : plugins_(plugins),store_(store),host_(std::move(host)) {}
    // 返回已加载并明确声明委托接口的领域、绑定与说明。
    nlohmann::json catalog() const;
    // 绑定当前实例、对象及主人原话，签发尚待确认的委托。
    Delegation propose(std::int64_t message,const std::string& package,const std::string& goal,std::string replaces={},const nlohmann::json* offered=nullptr);
    // 仅为当前宿主和原代次消耗一次授权，重试沿原工作查询。
    Delegation approve(const std::string& ref);
    // 核对当前绑定并读取领域回执，缺失或错误时保留已证结果及查询原因。
    nlohmann::json status(const std::string& ref);
    // 先撤回宿主资格，再尝试通知原工作取消。
    nlohmann::json withdraw(const std::string& ref);
  private:
    plugins::PluginManager& plugins_;
    DelegationStore store_;
    const std::string host_;
};
// 投影原工作归属和最新实效，可供主人及渠道复查。
nlohmann::json delegation_view(const Delegation& work);
}
