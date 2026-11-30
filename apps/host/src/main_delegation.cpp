#include "main_messages.hpp"
#include "application.hpp"
#include <algorithm>

namespace dfy::app {
using Json=nlohmann::json;
namespace {
// 解析一个固定命令字段，目标正文保留剩余的空格及换行。
std::string take(std::string_view& rest) {
    const auto first=rest.find_first_not_of(" \t");
    if (first==rest.npos) {rest={};return {};}
    rest.remove_prefix(first);
    const auto end=rest.find_first_of(" \t");
    std::string word(rest.substr(0,end));
    rest=end==rest.npos ? std::string_view{} : rest.substr(end);
    const auto next=rest.find_first_not_of(" \t");
    rest=next==rest.npos ? std::string_view{} : rest.substr(next);
    return word;
}
// 将宿主核对的原委托、权限和领域回执交给主人。
std::string describe_work(const Json& item) {
    const auto ref=item.at("reference").get<std::string>();
    std::string text=ref+"　"+item.at("goal").get<std::string>()+"\n"+item.at("package").get<std::string>()+
        " / "+item.at("binding").get<std::string>();
    const auto& phase=item.at("phase");
    if (phase=="proposed") text+=item.at("following").get<bool>() ? "　待批准" : "　原提案";
    else if (phase=="checking") text+="　派发已登记，是否接纳待核";
    else if (phase=="accepted") text+="　已接纳，退出待核";
    else if (phase=="declined") text+="　已拒绝";
    else text+="　已退出";
    text+=item.at("effect")=="applied" ? "，已生效" : item.at("effect")=="not_applied" ? "，未生效" : "，实效待核";
    if (!item.at("detail").get_ref<const std::string&>().empty()) text+="\n"+item.at("detail").get<std::string>();
    if (item.contains("lookup")) text+="\n本次未取得匹配原工作号和对象的新回执。";
    if (!item.at("following").get<bool>()) text+="\n已撤回跟进。";
    else if (item.value("approval",std::string{})=="expired") text+="\n批准已过期。请核对当前领域后用 /work revise "+ref+" 新目标 重新提案。";
    else if (phase=="proposed") text+="\n批准：/work approve "+ref;
    if (!item.at("previous").get_ref<const std::string&>().empty()) text+="\n修订自 "+item.at("previous").get<std::string>();
    if (!item.at("replacement").get_ref<const std::string&>().empty()) text+="\n后续委托 "+item.at("replacement").get<std::string>();
    if (item.contains("cancel")) text+=item.at("cancel")=="accepted" ? "\n领域已接收撤销请求。" : "\n领域收取撤销请求的结果待核。";
    return text;
}
}
// 复用持久聊天投递；系统回执没有模型回合，重启补写时信封保持一致。
void MainMessages::delegation_notice(const ChatOrigin& origin,const std::string& key,const std::string& text) {
    Json envelope{{"sender","host"},{"route","work"},{"text",text},{"delivery",key},
        {"replyTo",std::to_string(origin.message)}};
    commit_reply(envelope,origin);
}
// 主人文本命令在模型之外核权，普通问句仍经原回合选择查证工具。
// 步骤：解析显式操作 → 绑定原来信或原工作 → 发布带身份的真实结果。
void MainMessages::delegation_command(const ChatOrigin& origin,const std::string& text) {
    std::string_view rest(text);
    take(rest);
    const auto op=take(rest);
    const auto target=take(rest);
    const auto key="work-command/"+std::to_string(origin.message);
    std::string answer;
    if (op=="domains" && target.empty()) {
        for (const auto& domain:delegations_.catalog()) answer+=domain.at("package").get<std::string>()+" / "+
            domain.at("binding").get<std::string>()+"　"+domain.at("description").get<std::string>()+"\n";
        if (answer.empty()) answer="当前没有已加载的领域委托。";
    } else if (op=="list" && target.empty()) {
        for (const auto& work:DelegationStore(*store_).recent()) answer+=work.at("reference").get<std::string>()+
            "　"+work.at("goal").get<std::string>()+"\n";
        if (answer.empty()) answer="本档案还没有领域委托。";
    }
    else if (op=="propose" && !rest.empty()) answer=describe_work(delegation_view(delegations_.propose(origin.message,target,std::string(rest))));
    else if (op=="revise" && !rest.empty()) {
        auto original=DelegationStore(*store_).read(target);
        auto next=delegations_.propose(origin.message,original.package,std::string(rest),target);
        delegations_.withdraw(target);
        answer=describe_work(delegation_view(next));
    } else if (!target.empty() && rest.empty() && op=="approve") {
        delegation_due_=true;
        answer=describe_work(delegation_view(delegations_.approve(target)));
    } else if (!target.empty() && rest.empty() && op=="status") answer=describe_work(delegations_.status(target));
    else if (!target.empty() && rest.empty() && op=="cancel") answer=describe_work(delegations_.withdraw(target));
    else throw std::invalid_argument("work: expected domains, list, propose, approve, status, revise or cancel");
    delegation_notice(origin,key,answer);
}
// 每次推进至多查一份原工作，完成通知始终回复原委托，晚到结果不能投给新目标。
void MainMessages::advance_delegations() {
    const auto now=std::chrono::steady_clock::now();
    if (!delegation_due_ || now<delegation_poll_) return;
    delegation_poll_=now+std::chrono::milliseconds(250);
    try {
        DelegationStore records(*store_);
        auto work=records.next(delegation_cursor_);
        if (!work && delegation_cursor_) work=records.next(0);
        if (!work) {delegation_due_=false; delegation_cursor_=0; return;}
        delegation_cursor_=work->message;
        const auto result=delegations_.status(work->ref);
        if (result.at("phase")=="finished" || result.at("phase")=="declined") {
            const auto delivery=work->ref+"/completion";
            if (!store_->find("main",delivery)) delegation_notice(store_->chat_origin(work->message),delivery,describe_work(result));
            records.notified(work->ref);
        }
    } catch (const std::exception&) {
        delegation_poll_=now+std::chrono::seconds(1);
    }
}
// 主人回合可查询领域、提出待批准目标或读取回执；批准和撤销只接受原渠道的显式命令。
// 步骤：确认当前来源和受众 → 复核本轮披露范围 → 按本次原件登记提案或查询。
void MainMessages::register_delegation_tool() {
    const auto schema=R"({"type":"object","properties":{"operation":{"type":"string","enum":["domains","list","propose","status"]},"package":{"type":"string"},"goal":{"type":"string"},"reference":{"type":"string"}},"required":["operation"],"additionalProperties":false})";
    reply_tools_->add({"main/domain_work",app_.mailbox_host().identity,1,{"domain_work",
        "查 domains 取得领域和当前对象；propose 用 package 和 goal 创建待主人批准的委托；list 查最近委托；status 按 reference 查实效。",schema},true,true},
        [this](const agent::ToolInvocation& call) {
            if (!owner_memory_turn_ || !resume_context_current_ || parent_.first!=call.attempt.step.run || !parent_.second)
                return memory_receipt({{"reason","stale_owner_input"}},agent::ToolEffect::not_applied,false);
            const auto args=Json::parse(call.call.arguments);
            const auto& op=args.at("operation");
            Json value;
            auto effect=agent::ToolEffect::not_applied;
            if (op=="domains") {
                value=Json::array();
                for (const auto& entry:delegations_.catalog())
                    if (std::find(offered_domains_.begin(),offered_domains_.end(),entry)!=offered_domains_.end())
                        value.push_back(entry);
            } else if (op=="list") value=DelegationStore(*store_).recent();
            else if (op=="status") value=delegations_.status(args.at("reference"));
            else {
                const auto package=args.at("package").get<std::string>();
                const auto disclosed=std::find_if(offered_domains_.begin(),offered_domains_.end(),
                    [&](const Json& entry){return entry.at("package")==package;});
                if (disclosed==offered_domains_.end()) return memory_receipt({{"reason","domain_unavailable"}},effect,false);
                const auto work=delegations_.propose(parent_.second,package,args.at("goal"),{},&*disclosed);
                value=delegation_view(work);
                delegation_notice(parent_origin_,work.ref+"/proposal",describe_work(value));
                effect=agent::ToolEffect::applied;
            }
            return memory_receipt(std::move(value),effect);
        });
}
}
