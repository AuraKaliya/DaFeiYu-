#include "partner_loop.hpp"

namespace dfy::mc {
namespace {
// 借出仅在同步日志服务调用期间有效的字符串视图。
dfy_v2_string_view view(std::string_view value) noexcept { return {value.data(),value.size()}; }
}
// 在插件宿主线程登记跟随和物品转移事件，记录器不可用时保留原业务行为。
void PartnerLoop::register_action_log(dfy_v2_query_interface_fn host) noexcept {
    const void* table=nullptr;
    if (host(view(DFY_V2_LOG_INTERFACE),DFY_V2_LOG_VERSION,&table,nullptr) || !table) return;
    const auto* api=static_cast<const dfy_v2_log_api*>(table);
    if (api->header.interface_version!=DFY_V2_LOG_VERSION || api->header.struct_size<sizeof(*api) || !api->define || !api->submit) return;
    constexpr std::string_view spec=R"({"event":"action.accepted","version":1,"meaning":"MC 行动层首次接纳逻辑工作","level":"info","fields":{"action":"token","arguments":{"distance":"integer"}}})";
    if (!api->define(view(spec),&follow_event_,nullptr)) action_log_=api;
    try { transfers_.configure(api); } catch (...) {}
}
// 将原工作、真实工具步骤及接纳时的距离写入软件日志，异常独立于行动结算。
void PartnerLoop::log_follow(const ActionOrigin& origin, const std::string& work, const nlohmann::json& args) noexcept {
    if (!action_log_) return;
    try {
        const dfy_v2_log_context context{origin.session,origin.turn,origin.step,origin.attempt,origin.invocation,
            view(work),view(origin.trigger.kind),view(origin.trigger.event),view(origin.trigger.id)};
        const auto payload=nlohmann::json{{"action","follow"},{"arguments",{{"distance",args.value("distance",3)}}}}.dump();
        action_log_->submit(follow_event_,&context,view(payload),nullptr);
    } catch (...) {}
}
}
