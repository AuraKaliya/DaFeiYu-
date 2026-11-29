#pragma once
#include "application.hpp"
#include "inbox.hpp"
#include "board.hpp"
namespace dfy::app {
// 可控场景持有自己的会话、审批、受信状态与角色工具，仅链接到测试程序。
class ScenarioHost : public Application {
public:
    // 共用正式插件管理器与工具 ABI，以调用方提供的固定模型建立独立场景会话。
    ScenarioHost(const model::Config& config,const std::filesystem::path& packages,const std::filesystem::path& user, const model::Backend& backend, ApplicationRunConfig run = {});
    // 只绑定已加载且属于当前代次的真实角色声明。
    runtime::DomainId open_companion(const std::string& package);
    // 从已登记的实际插件能力打开固定场景收件。
    void listen_companion(runtime::DomainId id);
    // 推进真实插件和当前场景，直到原工作实际退出。
    runtime::RunResult advance_plugins();
    // 场景退出后才向正式管理器交还可卸载实例。
    plugins::ShutdownResult close_plugins() noexcept;
    // 查看原场景的真实结束、接管和最近回合身份。
    std::optional<CompanionStatus> companion_status() const;
    // 停止原场景并保留真实游戏控制释放的责任。
    void stop_companion(runtime::DomainId id);
    // 重新按原注册的工具读回地图。
    std::uint64_t refresh_companion(runtime::DomainId id);
    // 读取已签发的原工作状态。
    std::optional<CompanionState> companion_state(runtime::DomainId id) const { check(id); return reader_.state(); }
    // 读取同一出生的有效地址。
    std::optional<CompanionAddress> companion_address() const { return address_; }
    // 读取有界收件及缺口。
    std::optional<PlayerInboxStatus> companion_inbox(runtime::DomainId id) const { check(id); return inbox_.status(); }
    // 返回当前查看实际到达与发现的证据。
    std::optional<CompanionVisit> companion_visit(runtime::DomainId id) const { check(id); return visit_; }
    // 读取原玩家问题身份与发送回执。
    std::optional<CompanionQuestion> companion_question(runtime::DomainId id) const { check(id); return questions_.current(); }
    // 由可信测试入口答复原问题并登记单次采集。
    CollectionGrant authorize_companion(const CompanionAddress& address,std::uint64_t question,std::uint64_t revision,std::uint64_t command,std::uint64_t quantity);
    // 查看原问题的授权。
    std::optional<CollectionGrant> companion_collection(runtime::DomainId id) const { check(id); return questions_.grant(); }
    // 查看原游戏的实际接单。
    std::optional<DeliveryStatus> companion_delivery(runtime::DomainId id) const { check(id); return delivery_.status(); }
    // 查看实际挖掘数量和返程原回执。
    std::optional<MiningStatus> companion_mining(runtime::DomainId id) const { check(id); return mining_.status(); }
    // 查看原任务最近一次探索核实。
    std::optional<ExplorationReview> companion_review(runtime::DomainId id) const { check(id); return review_; }
    // 读取指定任务的场景快照。
    std::optional<ScenarioBoard> companion_board(runtime::DomainId id,std::optional<std::uint64_t> task = {},std::uint64_t after = 0) const { if(id != session_.id()) return {}; return board(task,after); }
    // 读取原消息窗口。
    CompanionDelta companion_messages(runtime::DomainId id,std::uint64_t after) const { check(id); return messages_.since(after); }
private:
    // 校验请求仍属于原场景会话。
    void check(runtime::DomainId expected) const;
    // 返回当前测试会话身份。
    runtime::DomainId id() const { return session_.id(); }
    // 核验原实例仍活动。
    bool bound() const;
    // 仅在未占用时启动原查看的固定工具回合。
    void start_visit();
    // 读取当前地图的实际状态。
    std::uint64_t refresh();
    // 更换世界时撤销旧查看与审批。
    void sync_binding();
    // 为原发言接纳单一查看。
    void accept_player();
    // 停止原场景并等待其动作退出。
    void close();
    // 对原生释放操作发起请求。
    void request_stop();
    // 保存实际退出的控制回执。
    void advance_control();
    // 按原任务检查探索进展。
    void review_exploration();
    // 提取同一次查看与后续审批和交付。
    BoardTask current_board_task() const;
    // 读取保留窗口内的场景任务。
    ScenarioBoard board(std::optional<std::uint64_t> task,std::uint64_t after) const;
    agent::Session session_;
    agent::ToolClock clock_;
    std::shared_ptr<agent::ToolCatalog> catalog_ = std::make_shared<agent::ToolCatalog>();
    std::unique_ptr<plugins::PluginTools> registration_;
    std::weak_ptr<plugins::PluginInstance> instance_;
    plugins::CompanionOffer offer_;
    std::string package_;
    CompanionStateReader reader_;
    CompanionMessages messages_;
    std::optional<CompanionAddress> address_;
    std::string actor_;
    std::optional<std::string> control_tool_,survey_tool_;
    std::optional<ControlReceipt> control_;
    std::unique_ptr<agent::ToolExecutor> control_executor_;
    std::shared_ptr<agent::ToolRequest> control_work_;
    std::optional<ExplorationReview> review_;
    std::uint64_t reviewed_request_ = 0;
    CompanionInbox inbox_;
    agent::ToolTime next_refresh_{};
    std::string visit_tool_;
    std::optional<std::string> ask_tool_;
    CompanionQuestions questions_;
    std::string admit_tool_, receipt_tool_;
    CompanionDelivery delivery_;
    std::string mine_tool_, return_tool_;
    CompanionMining mining_;
    std::optional<CompanionVisit> visit_;
    std::array<std::optional<BoardTask>, 8> past_visits_;
    std::size_t next_past_ = 0;
    std::uint64_t discarded_through_ = 0;
    std::shared_ptr<agent::TurnRequest> visit_work_;
    bool stopping_ = false;
};
// 测试专用管理入口按原场景状态显示与授权，生产 CLI 仅连接正式角色。
bool scenario_command(ScenarioHost& host,std::string_view command,std::ostream& out,std::ostream& errors);
// 启动固定模型验收宿主并写入本局测试计划板。
void run_scenario_host(ScenarioHost& host,const std::filesystem::path& package,const std::filesystem::path& root);
}
