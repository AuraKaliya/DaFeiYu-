#include "partner_loop.hpp"
#include "action_evidence.hpp"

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
    try {
        transfers_.configure(api);
        auto fields = action_fields(true,{},{});
        fields.update(nlohmann::json{{"action","token"},{"status","text"},{"reason","text"},{"effect","token"}});
        struct Definition { const char *event, *level, *meaning; };
        constexpr Definition definitions[] = {
            {"action.accepted","info","行动层首次接纳原工作"},{"action.finished","info","原工作实际退出并保留已观察效果"},
            {"action.settled","info","依赖额外拾取证据的节点最终结算"},
            {"action.refused","info","原行动最终未执行或未能完成"},{"action.stop_requested","info","对原工作请求停止"},
            {"action.unavailable","warn","桥接或回执服务暂时不可用"},{"action.recovered","info","原工作重新取得有效回执"},
            {"action.effect_pending","warn","原工作已退出但实际效果仍有未决部分"},
            {"action.exit_unconfirmed","warn","原工作退出尚待证实"},{"action.fault","error","原工作回执未通过契约校验"}
        };
        for (const auto& d : definitions) {
            const auto spec = nlohmann::json{{"event",d.event},{"version",std::string_view(d.event)=="action.accepted" ? 3 : 1},
                {"meaning",d.meaning},{"level",d.level},{"fields",fields}}.dump();
            dfy_v2_handle handle{};
            if (!api->define(view(spec),&handle,nullptr)) action_events_[d.event]=handle;
        }
    } catch (...) {}
}
// 截取行动参数和已校验实效，在宿主提供的文件、时间和实例身份下提交。
void PartnerLoop::write_action(std::string_view event, const ActionOrigin& o, std::string_view work, std::string_view skill,
    const nlohmann::json& args, std::string_view status, std::string_view reason, std::string_view effect,
    const nlohmann::json& receipt) const noexcept {
    const auto handle = action_events_.find(event);
    if (!action_log_ || handle == action_events_.end()) return;
    try {
        const dfy_v2_log_context context{o.session,o.turn,o.step,o.attempt,o.invocation,view(work),
            view(o.trigger.kind),view(o.trigger.event),view(o.trigger.id)};
        auto fields = action_fields(false,args,receipt);
        fields.update(nlohmann::json{{"action",skill},{"status",status},{"reason",reason},{"effect",effect}});
        const auto text = fields.dump();
        action_log_->submit(handle->second,&context,view(text),nullptr);
    } catch (...) {}
}

// 已有原工作且最终未派发时，记录可追溯的未执行原因。
void PartnerLoop::log_refusal(const ActionOrigin& origin, std::string_view work, std::string_view skill,
    const nlohmann::json& args, std::string_view reason) const noexcept {
    if (skill != "observe" && skill != "reply")
        write_action("action.refused",origin,work,skill,args,"not_started",reason,"none");
}

// 订阅实际工作，取箱、存箱和交物使用已注册的数量快照。
// 步骤：冻结来源和参数 → 在已验证回执处分辨接纳与终态 → 压制暂停续段及重复读回。
void PartnerLoop::watch_action(GameWork& work, const ActionOrigin& origin, std::string_view logical, std::string logical_id) noexcept {
    transfers_.watch(work,origin);
    if (!action_log_ || logical=="reply" || logical=="observe") return;
    try {
        const auto envelope = nlohmann::json::parse(work.arguments());
        auto args = envelope.value("arguments",envelope);
        const bool previously_accepted = !logical_id.empty() && follow_ && follow_->id==logical_id && follow_->accepted;
        if (logical_id.empty()) logical_id = work.id();
        const bool transfer = logical=="give_item" || logical=="store_item" || logical=="withdraw_item";
        // 同一工作持有接纳、退化和退出状态，重试只在证据改变时登记。
        // 步骤：处理控制或故障信号 → 确认首次接纳 → 投影终态与未决实效。
        work.observe_action([this,origin,args=std::move(args),skill=std::string(logical),id=std::move(logical_id),
            segment=work.id(),transfer,accepted=previously_accepted,ended=false,degraded=false,invalid=false,unknown=false,stop=false]
            (ActionSignal signal, std::string_view detail, GameEffect effect) mutable {
            if (ended) return;
            const auto emit = [&](auto event, auto status, auto reason, auto state) {
                write_action(event,origin,id,skill,args,status,reason,state);
            };
            const bool follow = skill=="follow";
            const bool in_motion = follow && motion_ && motion_->work==segment && follow_ && follow_->id==id;
            if (signal==ActionSignal::stop) {
                if (!stop && !(in_motion && follow_->pausing)) { emit("action.stop_requested","stopping",detail,"unknown"); stop=true; }
            } else if (signal==ActionSignal::unavailable) {
                if (detail.starts_with("{")) {
                    if (!transfer) emit("action.unavailable","not_started",nlohmann::json::parse(detail).value("reasonCode","work_receipt_unavailable"),"none");
                    ended=true;
                } else if (!degraded) { emit("action.unavailable","unavailable",detail,"unknown"); degraded=true; }
            } else if (signal==ActionSignal::recovered) {
                if (degraded || invalid) emit("action.recovered","receipt_verified","","unknown");
                degraded=invalid=false;
            } else if (signal==ActionSignal::invalid) {
                if (!invalid) emit("action.fault","invalid",detail,"unknown");
                invalid=true;
            } else if (signal==ActionSignal::unknown_exit) {
                if (!unknown && !transfer) emit("action.exit_unconfirmed","exit_unconfirmed","","unknown");
                unknown=true;
            } else if (signal==ActionSignal::refused) {
                if (in_motion && follow_->pausing) return;
                log_refusal(origin,id,skill,args,detail);
                ended=true;
            } else if (transfer && signal == ActionSignal::exited) {
                const auto body = nlohmann::json::parse(detail);
                const auto status = body.value("status","");
                if (body.contains("transfer") || body.contains("withdrawal") || body.contains("deposit"))
                    write_action("action.finished",origin,id,skill,args,status,body.value("reasonCode",""),
                        effect==GameEffect::observed ? "observed" : effect==GameEffect::none ? "none" : "unknown",body);
                ended=true;
            } else if (!transfer) {
                if (accepted && signal==ActionSignal::running) return;
                const auto body = detail.empty() ? nlohmann::json::object() : nlohmann::json::parse(detail);
                const auto status = body.value("status",body.value("phase","running"));
                const bool running = signal==ActionSignal::running;
                const bool attempted = body.value("started",false) || body.value("moved",false) || body.value("placementAttempted",false) ||
                    body.value("craftAttempted",false) || body.value("broken",0)>0 ||
                    (body.contains("meal") && body.at("meal").value("attempted",false)) ||
                    (body.contains("pickup") && body.at("pickup").is_object() && body.at("pickup").value("approachAttempted",false));
                if (!accepted && (running || attempted || status=="done" || status=="arrived" || effect==GameEffect::observed)) {
                    if (follow) {
                        log_follow(origin,id,args);
                        if (in_motion) follow_->accepted=true;
                    }
                    else emit("action.accepted","accepted","","unknown");
                    accepted=true;
                }
                if (running || (in_motion && (follow_->pausing || (accepted && !motion_->stopping && status=="blocked")))) return;
                const bool declined = !accepted && (status=="blocked" || status=="failed" || status=="stopped");
                const auto why = body.value("reasonCode",body.value("reason",std::string{}));
                const bool movement = skill=="move" || skill=="start_move";
                if (movement && status=="done" && !body.value("arrived",false) && !body.contains("meeting")) effect=GameEffect::unknown;
                const auto state = effect==GameEffect::observed ? "observed" : effect==GameEffect::none ? "none" : "unknown";
                const bool uncertain_mine = skill=="mine" && body.value("started",false) &&
                    (!body.contains("pickup") || body.at("pickup").is_null() || body.at("pickup").at("lower")!=body.at("pickup").at("upper"));
                if ((attempted && effect==GameEffect::unknown) || uncertain_mine ||
                    (movement && accepted && effect==GameEffect::unknown))
                    write_action("action.effect_pending",origin,id,skill,args,status,why,state,body);
                write_action(declined ? "action.refused" : "action.finished",origin,id,skill,args,status,why,
                    state,body);
                ended=true;
            }
        });
    } catch (...) {}
}

// 将角色释放请求与原控制票据的实际释放或未确认回执分开归档。
void PartnerLoop::log_control(const ActionOrigin& origin, const std::string& id, const std::string& args,
    std::string_view phase) const noexcept {
    try {
        const bool pending = phase=="requested", released=phase=="released";
        write_action(pending ? "action.stop_requested" : released ? "action.finished" : "action.exit_unconfirmed",
            origin,id,"stop",nlohmann::json::parse(args),phase,"",released ? "observed" : "unknown");
    } catch (...) {}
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
