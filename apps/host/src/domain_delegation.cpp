#include "domain_delegation.hpp"
#include <dafeiyu/delegation_abi_v2.h>
#include <dafeiyu/utf8.hpp>

namespace dfy::app {
using Json=nlohmann::json;
namespace {
using Api=dfy_v2_delegation_api;
struct Endpoint {
    std::shared_ptr<plugins::PluginInstance> instance;
    plugins::InstanceCapability<Api> capability;
    std::string binding,description;
};
// 仅在实例保护期间复制可核验的 UTF-8 借用回执。
std::string copy_text(dfy_v2_string_view value,std::size_t limit) {
    if (value.length>limit || (value.length && !value.data)) throw std::runtime_error("work: invalid string");
    std::string result(value.data ? value.data : "",static_cast<std::size_t>(value.length));
    if (result.find(char{})!=result.npos || !runtime::valid_utf8(result)) throw std::runtime_error("work: invalid UTF-8");
    return result;
}
// 为单次插件调用借用宿主持有的文本。
dfy_v2_string_view view(const std::string& value) {return {value.data(),value.size()};}
// 在活动实例内获取当前对象；缺失能力或契约无效的领域不对外披露。
// 步骤：按包定位 → 检查函数表 → 在代码持有期间复制声明。
std::optional<Endpoint> endpoint(plugins::PluginManager& plugins,const std::string& package) {
    try {
        auto instance=plugins.instance(package);
        auto cap=instance->query<Api>(DFY_V2_DELEGATION_INTERFACE,DFY_V2_DELEGATION_VERSION);
        if (!cap) return {};
        auto fields=instance->invoke(*cap,[](const auto& api,auto* native) {
            if (!api.describe || !api.start || !api.read || !api.cancel) throw std::runtime_error("work: incomplete interface");
            dfy_v2_delegation_description out{sizeof(out)};
            dfy_v2_error error{};
            if (api.describe(native,&out,&error)!=DFY_V2_OK || error.length || out.struct_size!=sizeof(out) || out.reserved)
                throw std::runtime_error("work: invalid binding");
            return std::pair{copy_text(out.binding,128),copy_text(out.description,512)};
        });
        if (fields.first.empty() || fields.second.empty()) return {};
        return Endpoint{std::move(instance),std::move(*cap),std::move(fields.first),std::move(fields.second)};
    } catch (const std::exception&) { return {}; }
}
// 比较跨进程只读查证所需的包版本和领域对象。
bool matches(const Endpoint& endpoint,const Delegation& work) {
    return endpoint.instance->plugin_version()==work.version && endpoint.binding==work.binding;
}
}
// 私聊只披露同一档案的原目标、绑定和已有领域事实。
Json delegation_view(const Delegation& work) {
    return {{"reference",work.ref},{"package",work.package},{"binding",work.binding},{"goal",work.goal},
        {"phase",work.phase},{"effect",work.effect},{"following",work.following},{"detail",work.detail},
        {"previous",work.previous},{"replacement",work.replacement}};
}
// 已加载的有效提供方各自返回其领域声明。
Json DomainDelegations::catalog() const {
    Json out=Json::array();
    for (const auto& item:plugins_.loaded()) if (item.phase==plugins::InstancePhase::active)
        if (auto current=endpoint(plugins_,item.id)) out.push_back({{"package",item.id},
            {"binding",current->binding},{"description",current->description},{"version",current->instance->plugin_version()},
            {"generation",std::to_string(current->instance->generation())}});
    return out;
}
// 为明确的对象签发提案，当前授权只在该宿主及实例有效。
Delegation DomainDelegations::propose(std::int64_t message,const std::string& package,const std::string& goal,std::string replaces,const Json* offered) {
    auto current=endpoint(plugins_,package);
    if (!current) throw std::invalid_argument("work: domain unavailable");
    if (offered && (offered->at("binding")!=current->binding || offered->at("version").get_ref<const std::string&>()!=current->instance->plugin_version() ||
        offered->at("generation")!=std::to_string(current->instance->generation()))) throw std::invalid_argument("work: domain changed");
    return store_.propose(message,package,std::string(current->instance->plugin_version()),current->binding,
        host_,std::to_string(current->instance->generation()),goal,std::move(replaces));
}
// 在档案取得唯一派发资格后才通知领域；返回失败也不重发可能已到达的指令。
// 步骤：校验提案及实例 → 提交派发标记 → 携原号提交 → 保存已证接纳。
Delegation DomainDelegations::approve(const std::string& ref) {
    auto work=store_.read(ref);
    if (work.phase!="proposed" || !work.following) return work;
    auto current=endpoint(plugins_,work.package);
    if (!current || !matches(*current,work) || work.host!=host_ ||
        work.generation!=std::to_string(current->instance->generation())) throw std::invalid_argument("work: stale proposal");
    if (store_.claim(work)) {
        dfy_v2_error error{};
        const auto code=current->instance->invoke(current->capability,[&](const auto& api,auto* native) {
            return api.start(native,view(ref),view(work.binding),view(work.goal),&error);
        });
        if (code==DFY_V2_OK && !error.length) store_.observe(ref,true,false,"unknown","");
        else if (code==DFY_V2_INVALID_ARGUMENT || code==DFY_V2_BUSY)
            store_.observe(ref,false,true,"not_applied",code==DFY_V2_BUSY ? "领域忙碌，未接纳" : "领域拒绝目标，未接纳");
    }
    return store_.read(ref);
}
// 依据当前对象的原工作回执更新事实，缺席、换绑和畸形回执都不推断实效。
// 步骤：取原件 → 复核领域对象 → 按原号查询 → 持久化有效结果。
Json DomainDelegations::status(const std::string& ref) {
    const auto work=store_.read(ref);
    auto result=delegation_view(work);
    if ((work.phase=="finished" && work.effect!="unknown") || work.phase=="declined") return result;
    auto current=endpoint(plugins_,work.package);
    if (work.phase=="proposed") {
        if (work.following && (!current || !matches(*current,work) || work.host!=host_ ||
            work.generation!=std::to_string(current->instance->generation()))) result["approval"]="expired";
        return result;
    }
    if (!current || !matches(*current,work)) { result["lookup"]="unavailable"; return result; }
    bool accepted=false,exited=false;
    std::string effect,detail;
    const bool valid=current->instance->invoke(current->capability,[&](const auto& api,auto* native) {
        dfy_v2_delegation_receipt out{sizeof(out)};
        dfy_v2_error error{};
        if (api.read(native,view(ref),view(work.binding),&out,&error)!=DFY_V2_OK || error.length ||
            out.struct_size!=sizeof(out) || out.accepted>1 || out.exited>1 ||
            out.effect<DFY_V2_TOOL_NOT_APPLIED || out.effect>DFY_V2_TOOL_UNKNOWN ||
            (!out.accepted && out.effect==DFY_V2_TOOL_APPLIED)) return false;
        accepted=out.accepted!=0; exited=out.exited!=0;
        effect=out.effect==DFY_V2_TOOL_APPLIED ? "applied" : out.effect==DFY_V2_TOOL_NOT_APPLIED ? "not_applied" : "unknown";
        detail=copy_text(out.detail,2048);
        return true;
    });
    const bool previously_accepted=work.phase=="accepted" || work.phase=="finished";
    if (!valid || (previously_accepted && !accepted) || (work.phase=="finished" && !exited) ||
        (work.effect!="unknown" && effect!="unknown" && work.effect!=effect)) {
        result["lookup"]="unverified";
        return result;
    }
    if (accepted==previously_accepted && exited==(work.phase=="finished") && effect==work.effect && detail==work.detail)
        return result;
    store_.observe(ref,accepted,exited,effect,detail);
    return delegation_view(store_.read(ref));
}
// 撤回原提案或在途工作的通知资格，取消请求的成功与原工作退出独立记录。
Json DomainDelegations::withdraw(const std::string& ref) {
    const auto work=store_.read(ref);
    store_.withdraw(ref);
    auto result=delegation_view(store_.read(ref));
    if (work.phase=="proposed" || work.phase=="finished" || work.phase=="declined") return result;
    auto current=endpoint(plugins_,work.package);
    result["cancel"]="unconfirmed";
    if (current && matches(*current,work)) {
        dfy_v2_error error{};
        const auto code=current->instance->invoke(current->capability,[&](const auto& api,auto* native) {
            return api.cancel(native,view(ref),view(work.binding),&error);
        });
        if (code==DFY_V2_OK && !error.length) result["cancel"]="accepted";
    }
    return result;
}
}
