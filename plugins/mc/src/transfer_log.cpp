#include "transfer_log.hpp"
#include "partner_effect.hpp"

namespace dfy::mc {
namespace {
using Json = nlohmann::json;
// 借出同步日志服务调用所需的 UTF-8 字节。
dfy_v2_string_view bytes(std::string_view s) noexcept { return {s.data(),s.size()}; }
}

// 注册固定等级及完整字段，取箱短缺和交物去向分别使用各自的数量契约。
void TransferLog::configure(const dfy_v2_log_api* api) {
    api_ = api;
    const Json base{{"action","token"},{"withdrawalWork","text"},{"item","text"},{"requested","integer"},
        {"recipient","text"},{"observation","text"},{"order","integer"}};
    // 这些公共字段在接纳、原回执和迟到回执中保持一致。
    const auto define = [&](const std::string& name, int version, const char* level, const char* meaning, Json extra) {
        auto fields = base;
        if (extra.is_object()) fields.update(extra);
        const auto spec = Json{{"event",name},{"version",version},{"level",level},{"meaning",meaning},{"fields",fields}}.dump();
        dfy_v2_handle handle{};
        if (!api->define(bytes(spec),&handle,nullptr)) events_[name] = handle;
    };
    define("action.accepted",2,"info","取箱或交付的逻辑工作首次接纳",{});
    define("withdrawal.verified",1,"info","箱与伙伴库存双边核实的实取及未取数",{{"withdrawn","integer"},{"remaining","integer"},{"reason","text"}});
    define("withdrawal.pending",1,"warn","原取箱工作尚待双边核对",{{"limit","integer"},{"reason","text"}});
    define("deposit.verified",1,"info","箱与伙伴库存双边核实的实存及未存数",{{"stored","integer"},{"remaining","integer"},{"reason","text"}});
    define("deposit.pending",1,"warn","原存箱工作尚待双边核对",{{"limit","integer"},{"reason","text"}});
    const Json counts{{"submitted","integer"},{"thrown","integer"},{"recipientPicked","integer"},{"otherPicked","integer"},
        {"throwUnknown","integer"},{"pickupUnknown","integer"},{"pending","integer"},{"notSubmitted","integer"},{"reason","text"}};
    define("handoff.verified",1,"info","已提交交物的去向核清",counts);
    define("handoff.pending",1,"warn","已提交交物仍有数量待核",counts);
    define("transfer.refused",1,"info","原行动在执行前终止",{{"reason","text"}});
    define("transfer.unavailable",1,"warn","原工作因回执服务拒绝登记而未派发",{{"reason","text"}});
    define("transfer.exit_unconfirmed",1,"warn","原行动已可能提交但退出与最终数量待核",{});
}

// 事件携带原始关联键，宿主负责时间、实例和文件序号。
void TransferLog::emit(const Entry& entry, const std::string& event, Json fields) const {
    const auto handle = events_.find(event);
    if (handle == events_.end()) return;
    fields.update(entry.identity);
    const auto& o = entry.origin;
    const dfy_v2_log_context context{o.session,o.turn,o.step,o.attempt,o.invocation,bytes(entry.id),
        bytes(o.trigger.kind),bytes(o.trigger.event),bytes(o.trigger.id)};
    const auto content = fields.dump();
    api_->submit(handle->second,&context,bytes(content),nullptr);
}

// 绑定已校验的工作；显式复查使用原证据所属世界和工作，不借用查询回合的身份。
// 步骤：择取行动或回执读口 → 固定原身份 → 在首次接纳及证据改变时输出。
void TransferLog::watch(GameWork& work, const ActionOrigin& origin) noexcept {
    if (!api_ || (work.skill()!="withdraw_item" && work.skill()!="store_item" && work.skill()!="give_item" && work.skill()!="observe")) return;
    try {
        const auto envelope = Json::parse(work.arguments());
        const auto& args = envelope.at("arguments");
        const auto world = envelope.at("context").at("generation").get<std::string>();
        if (world!=active_world_) { pending_.clear(); active_world_=world; }
        if (work.skill()=="observe") {
            const auto mode = args.value("mode","");
            if (mode!="handoff_receipt" && mode!="chest_receipt") return;
            const auto key = std::make_pair(world,args.at("work").get<std::string>());
            work.on_receipt([this,key,mode](const PartnerReply* reply,std::uint32_t) {
                const auto it = pending_.find(key);
                if (it==pending_.end() || !reply || !reply->exited) return;
                const auto entry = it->second;
                const auto body = Json::parse(reply->payload);
                const auto field = mode=="handoff_receipt" ? "handoffReceipt" : "chestReceipt";
                if (body.contains(field)) snapshot(entry,body.at(field),true);
            });
            return;
        }
        const bool take = work.skill()=="withdraw_item";
        auto entry = std::make_shared<Entry>();
        entry->id = work.id();
        entry->generation = world;
        entry->origin = origin;
        entry->identity = {{"action",work.skill()},{"withdrawalWork",take ? work.id() : args.value("withdrawalWork","")},
            {"requested",args.at("count")},{"item",std::string(item_name(args.at("item").get_ref<const std::string&>()))},
            {"order",envelope.at("context").at("order")},{"observation",args.at("observation")},{"recipient",args.value("recipient","")}};
        work.on_receipt([this,entry](const PartnerReply* reply,std::uint32_t admission) {
            if (admission!=DFY_V2_OK) {
                if (!entry->final) emit(*entry,"transfer.unavailable",{{"reason",admission==DFY_V2_RESOURCE_EXHAUSTED ?
                    "work_receipt_capacity" : "work_receipt_unavailable"}});
                entry->final=true;
                return;
            }
            receive(entry,reply);
        });
    } catch (...) {} // 日志服务故障独立于游戏动作。
}

// 只在行动接口已取得真实工作回执时计接纳，失联时保留数量未知。
// 步骤：区分提交未知和真实接纳 → 处理终态 → 沿同一票据消费迟到实收。
void TransferLog::receive(const std::shared_ptr<Entry>& e, const PartnerReply* reply) {
    if (e->final) return;
    if (!reply) {
        if (e->last.is_null()) {
            emit(*e,"transfer.exit_unconfirmed",Json::object());
            e->last="exit_unconfirmed";
            if (e->generation==active_world_) pending_[{e->generation,e->id}]=e;
        }
        return;
    }
    const auto body = reply->exited ? Json::parse(reply->payload) : Json::object();
    if (!e->accepted && (!reply->exited || body.contains("withdrawal") || body.contains("deposit") || body.contains("transfer"))) {
        emit(*e,"action.accepted",Json::object());
        e->accepted = true;
    }
    if (!reply->exited) return;
    snapshot(e,body,false);
    if (!e->final && body.contains("handoffReceipt")) snapshot(e,body.at("handoffReceipt"),true);
}

// 核对原取出基线或交物封存范围，只按已验证的数量写累计快照。
// 步骤：锁定原依据 → 分别结算箱内外与实际拾取 → 排除重复或倒退的证据。
void TransferLog::snapshot(const std::shared_ptr<Entry>& e, const Json& body, bool recheck) {
    const bool take = e->identity.at("action")=="withdraw_item";
    const bool store = e->identity.at("action")=="store_item";
    const char* chest = take ? "withdrawal" : "deposit";
    const auto reason = recheck ? std::string("receipt_rechecked") : body.value("reasonCode",body.value("status",""));
    Json counts = Json::object();
    std::string event;
    bool pending = false;
    if ((take || store) && (recheck || body.contains(chest))) {
        const auto& proof = recheck ? body : body.at(chest);
        if (proof.value("direction","")!=(take ? "withdraw" : "") || proof.at("work")!=e->id || proof.at("generation")!=e->generation ||
            proof.at("sourceMessage")!=e->identity.at("order") || proof.at("item")!=e->identity.at("item") ||
            proof.at("requested")!=e->identity.at("requested") || proof.at("observation")!=e->identity.at("observation")) return;
        auto basis = chest_transfer_basis(proof);
        if (recheck && !e->basis.is_null() && basis!=e->basis) return;
        e->basis = std::move(basis);
        e->identity["recipient"] = proof.value("deliverTo","");
        pending = proof.at("state")=="pending";
        event=std::string(chest)+(pending ? ".pending" : ".verified");
        if (pending) counts["limit"]=proof.at("limit");
        else {
            const char* moved=take ? "withdrawn" : "stored";
            counts={{moved,proof.at(moved)},{"remaining",proof.at("remaining")}};
        }
    } else if (!take && !store && (recheck || body.contains("transfer"))) {
        const auto& transfer = recheck ? body : body.at("transfer");
        const auto submitted = transfer.at("submitted").get<int>();
        const auto proof = body.value("receipt",Json::object());
        const int received = proof.value("recipientPicked",0), other = proof.value("otherPicked",0);
        const int thrown = proof.value("thrown",0), unknownThrow = proof.value("throwUnknown",submitted);
        const int unknownPickup = proof.value("pickupUnknown",0);
        if (recheck) {
            if (transfer.at("work")!=e->id || transfer.at("generation")!=e->generation ||
                e->identity.at("withdrawalWork")!=transfer.value("withdrawalWork","") ||
                transfer.at("recipient")!=e->identity.at("recipient") || transfer.at("observation")!=e->identity.at("observation") ||
                transfer.at("requested")!=e->identity.at("requested") || transfer.at("order")!=e->identity.at("order") ||
                transfer.at("item")!=e->identity.at("item")) return;
        }
        const Json basis{{"submitted",submitted},{"sourceThrough",recheck ? transfer.at("sourceThrough") : proof.value("throughSeq",Json(nullptr))},
            {"dimension",recheck ? transfer.at("dimension") : body.at("handoff").at("dimension")},
            {"stream",proof.value("stream","")},{"afterSeq",proof.value("afterSeq",0ULL)}};
        if (!e->basis.is_null() && basis!=e->basis) return;
        e->basis=basis;
        pending = unknownThrow+unknownPickup>0;
        event = pending ? "handoff.pending" : "handoff.verified";
        counts={{"submitted",submitted},{"thrown",thrown},{"recipientPicked",received},{"otherPicked",other},
            {"throwUnknown",unknownThrow},{"pickupUnknown",unknownPickup},{"pending",unknownThrow+unknownPickup},
            {"notSubmitted",e->identity.at("requested").get<int>()-submitted}};
        if (e->last.is_object() && (received<e->last.value("recipientPicked",0) ||
            other<e->last.value("otherPicked",0) || thrown<e->last.value("thrown",0))) return;
    } else {
        if (recheck) return;
        event="transfer.refused";
    }
    if (counts==e->last) return;
    e->last=counts;
    counts["reason"]=reason;
    emit(*e,event,std::move(counts));
    const auto key=std::make_pair(e->generation,e->id);
    if (pending) {
        if (e->generation==active_world_) pending_[key]=e;
    } else { e->final=true; pending_.erase(key); }
}
}
