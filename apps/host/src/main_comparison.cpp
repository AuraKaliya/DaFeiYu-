#include "main_messages.hpp"
#include "task_reflection.hpp"
#include "application.hpp"
#include <algorithm>

namespace dfy::app {
using Json=nlohmann::json;
// 只凭当前回合上次未定位的比较词和主人最新送达模型的补充，允许一次新定位。
// 步骤：核实回合与送模步骤 → 保留原查询范围中的词 → 逐一核实补充原话中的新词。
bool MainMessages::can_clarify_comparison(agent::StepId step,const std::vector<std::string>& topics) const {
    const auto& turn=app_.conversation().current_;
    if (!turn || turn->run_id()!=step.run || unresolved_comparison_topics_.empty() || topics.empty() || topics.size()>3) return false;

    const auto& inputs=turn->inputs();
    const auto latest=std::find_if(inputs.rbegin(),inputs.rend(),[&](const auto& input) {
        return input.state==agent::InputState::submitted && input.model_step>search_step_ && input.model_step<=step.sequence;
    });
    if (latest==inputs.rend()) return false;

    bool has_new_term=false;
    for (const auto& term:topics) {
        if (std::ranges::find(unresolved_comparison_topics_,term)!=unresolved_comparison_topics_.end()) continue;
        if (term.empty() || latest->text.find(term)==std::string::npos) return false;
        has_new_term=true;
    }
    return has_new_term;
}

// 以本轮状态样本交付两份渠道读回、精确换算及判断依据。
agent::DecisionStatusSource MainMessages::observation_source(std::uint64_t turn,const Json& result) const {
    static const auto schema=[] {
        const Json str{{"type","string"}},flag{{"type","boolean"}};
        const auto obj=[](Json fields){return Json{{"type","object"},{"properties",std::move(fields)},{"additionalProperties",false}};};
        const auto list=[](Json items){return Json{{"type","array"},{"items",std::move(items)}};};
        Json fields=Json::object();
        for(const auto k:{"reference","readTool","originalRef","originalTool","object","measure","label","checkpoint","observer","sample",
            "value","unit","normalizedValue","normalizedUnit"}) fields[k]=str;
        const auto item=obj({{"state",str},{"reason",str},{"partial",flag},{"facts",list(obj(fields))}});
        return Json::array({{{"key","memory.observations"},{"version",1},{"description","本体按渠道原回执核对的对象、检查点、采样方和单位"},
            {"defaultAttention",{{"mode","explicit"}}},{"snapshotRead",false},{"valueSchema",obj({{"items",list(item)},{"limited",flag},{"ambiguous",flag}})}}}).dump();
    }();
    return {"memory",schema,Json::array({{{"key","memory.observations"},{"version",1},{"subject",store_->conversation()},{"fact",turn},{"value",result}}}).dump()};
}
// 主人声明可比性；事后整理的依据在查询中保留其标记。
void MainMessages::manage_case(const std::vector<std::string>& words) {
    if (words.size()==8 && words[1]=="define")
        store_->define_case(words[2],{{"object",words[3]},{"measure",words[4]},{"unit",words[5]},{"conditions",words[6]},{"criterion",words[7]}});
    else if (words.size()==5 && words[1]=="attach") store_->attach_case({words[2],words[3]},words[4]);
    else if (words.size()==4 && (words[1]=="alias" || words[1]=="unalias")) store_->case_alias(words[2],words[3],words[1]=="unalias");
    else throw std::invalid_argument("comparison: expected define, attach, alias or unalias");
    memory_revision_=store_->memory_revision(); if(reflection_ && words[1]=="attach") reflection_->interrupt();
}
// 按回合及实际检索步骤签发独立事实，让澄清后的原件与此前的空结果均可追溯。
agent::DecisionStatusSource MainMessages::case_source(agent::StepId step,const Json& result) const {
    static const auto schema=[] {
        const Json str{{"type","string"}},num{{"type","integer"}},flag{{"type","boolean"}};
        const auto obj=[](Json fields){return Json{{"type","object"},{"properties",std::move(fields)},{"additionalProperties",false}};};
        const auto list=[](const Json& element){return Json{{"type","array"},{"items",element}};};
        Json fields=Json::object();
        for(const auto k:{"reference","origin","checkpoint","attribution","actionTool","readTool","actionRef","receiptRef","expected","actual","effect",
            "author","exit","report","summaryKind"}) fields[k]=str;
        fields["met"]=flag; fields["partial"]=flag;
        const auto scope=obj({{"object",str},{"measure",str},{"unit",str},{"conditions",str},{"criterion",str}});
        const auto authored=obj({{"reference",str},{"author",str},{"standing",str},{"previousReference",str},{"judgement",str},{"text",str},{"cites",list(str)}});
        const auto item=obj({{"reference",str},{"scope",scope},{"state",str},{"nativeCount",num},{"reportCount",num},{"pathCount",num},{"nextOffset",num},
            {"facts",list(obj(fields))},{"opinion",authored},{"conflictRefs",list(str)}});
        return Json::array({{{"key","memory.comparisons"},{"version",2},{"description","按对象与适用条件选择的跨工具证据、大肥鱼的解释及需要澄清的歧义"},
            {"defaultAttention",{{"mode","explicit"}}},{"snapshotRead",false},{"valueSchema",obj({{"items",list(item)},{"limited",flag},{"ambiguous",flag}})}}}).dump();
    }();
    const auto subject=store_->conversation()+"/session/"+std::to_string(step.run.session)+"/turn/"+std::to_string(step.run.sequence);
    return {"memory",schema,Json::array({{{"key","memory.comparisons"},{"version",2},{"subject",subject},{"fact",step.sequence},{"value",result}}}).dump()};
}
}
