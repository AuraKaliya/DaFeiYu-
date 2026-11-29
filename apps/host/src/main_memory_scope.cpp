#include "main_messages.hpp"
#include "application.hpp"
#include <algorithm>
#include <initializer_list>

namespace dfy::app {
namespace {
using Words=std::initializer_list<std::string_view>;
// 取匹配的句首标记，按调用方指定的长词优先顺序处理。
std::string_view leading(std::string_view part,Words choices) {
    for (auto word:choices) if (part.starts_with(word)) return word;
    return {};
}
// 仅移除直接检索话语中的语气及请求名词，保留目标自身原文。
std::string_view lookup_object(std::string_view part) {
    const auto start=part.find_first_not_of(" \t\r\n");
    if (start==part.npos) return {};
    part=part.substr(start,part.find_last_not_of(" \t\r\n")-start+1);
    for (std::string_view end:{"呢","吧","的记录在哪里","的结果怎么样","情况如何","怎么样","的记录","的情况","的原件","的资料","的结果","的读数","的依据","的那份"})
        if (part.ends_with(end)) part.remove_suffix(end.size());
    return part;
}
// 普通转述中的对象不能代替本人的新定位；直接更正和第一人称目标另按指令分流。
bool reports_other(std::string_view part) {
    return (!part.starts_with("我") || part.starts_with("我听") || part.starts_with("我转述")) &&
        (part.find("说")!=part.npos || part.find("提到")!=part.npos || part.find("告诉")!=part.npos ||
        part.find("转述")!=part.npos || part.find("问起")!=part.npos);
}
// 识别明确要求继续却没有对象的话语，避免把限定词或“哪个”送入检索。
bool unspecified(std::string_view part) {
    for (std::string_view marker:{"说不准","说不清","不确定","不清楚","不知道是哪个","记不清","没想好","忘了是哪个"})
        if (part.find(marker)!=part.npos) return true;
    return false;
}
}
// 将明确指令和自然问句中的正向目标与排除片段分开，普通聊天沿用正常语义检索。
// 步骤：按分句识别排除、改正及继续请求 → 保留独立正向目标 → 区分停止与待澄清。
MainMessages::LookupScope MainMessages::LookupScope::read(std::string_view text,bool supplement) {
    LookupScope scope;
    bool continuing=false,requested_more=false,uncertain=false,revision=false,literal=false;
    std::string natural;
    bool reported=false;
    // 对每个独立分句提取本人的排除、明确改查或自然提问。
    // 步骤：核对引语和礼貌前缀 → 保留排除与更正 → 取完整正向短语。
    const auto clause=[&](std::string_view raw,bool question) {
        auto part=lookup_object(raw);
        if (part.empty()) return;
        if (!leading(part,{"“","「","『","'","\""}).empty()) {reported=true; return;}
        if (question && (part=="好吗" || part=="行吗" || part=="可以吗" || part=="明白吗" || part=="对吗")) return;
        const auto polite=leading(part,{"可不可以","能不能","能否","能","可以","麻烦你","麻烦","请你","请","帮我","我只想","我希望","我想"});
        part.remove_prefix(polite.size());
        part.remove_prefix(leading(part,{"暂时先","现在先","暂时","先"}).size());
        if (part.ends_with("吗")) part.remove_suffix(std::string_view("吗").size());
        const auto negative=leading(part,{"我没有让你查","我没让你查","我没说要查","我没叫你查","不是让你查","不要再查","不要查","不用再查","不用查","不必查","别再查","别查","不查","不要看","不用看","别看","跳过","排除","并非","不是"});
        if (!negative.empty()) {
            scope.excluded.emplace_back(lookup_object(part.substr(negative.size())));
            return;
        }
        for (std::string_view end:{"不用再查了","不用查了","不必查了","别查了","不用再查","不需要查","不必再查","不用查","不必查","不要查","别查","不用看","不看"})
            if (part.ends_with(end)) {
                auto object=lookup_object(part.substr(0,part.size()-end.size()));
                for (std::string_view modifier:{"暂时","先"}) if (object.ends_with(modifier)) object.remove_suffix(modifier.size());
                scope.excluded.emplace_back(object);
                return;
            }
        if (!leading(part,{"刚才说错","刚才弄错","我说错","我改一下","改一下","说错了","说错","更正一下"}).empty()) {
            revision=true; reported=false;
            scope.positive.clear(); scope.excluded.clear(); natural.clear();
            return;
        }
        if (reports_other(part)) {reported=true; return;}
        if (reported && leading(part,{"我指","我说的是","我想查","现在查","改查"}).empty()) return;

        const auto verb=leading(part,{"继续查","接着查","还要查","还得查","继续找"});
        if (!verb.empty()) { requested_more=true; continuing=true; }
        if (unspecified(part)) { uncertain=true; return; }
        auto action=leading(part,{"现在改查","现在只查","现在查","还是查","换成查","改成查","改为查","改查","只查","回想 ","再看看","再查一下","查一下","查一查","查查","查回","查询","查找","查看","看看","看一下","查","看","我指的是","我说的是","我指","指的是","就是","而是","指"});
        if (action.empty() && supplement) action=leading(part,{"这是","是"});
        if (!action.empty()) {
            if (supplement && !leading(part,{"现在查","现在改查","现在只查","改查","换成查","改成查","改为查"}).empty()) revision=true;
            auto object=lookup_object(part.substr(action.size()));
            if (!object.empty()) {
                // “查 + 独立称呼”也能直接定位，指代近期材料或带说明的普通语义请求沿用原来的检索。
                const bool direct_name=(action=="查" || action=="只查") && !raw.ends_with("吗") && object.find("的")==object.npos &&
                    leading(object,{"那","这","刚才","之前","上次","最近","本体"}).empty();
                literal|=raw.ends_with("的记录") || raw.ends_with("的资料") || raw.ends_with("的原件") ||
                    direct_name || !leading(part,{"现在查","现在只查","改查","换成查","回想 "}).empty();
                if (!scope.positive.empty()) scope.positive+=' ';
                scope.positive+=object;
            }
            continuing=true;
            return;
        }
        if (!verb.empty()) {
            auto object=lookup_object(part.substr(verb.size()));
            if (!(object.empty() || object=="一下" || object=="那个" || object=="哪份" || object=="哪个")) scope.positive+=object;
            return;
        }
        const auto query=question || raw.find("的记录")!=raw.npos || raw.find("的结果")!=raw.npos || raw.ends_with("呢") ||
            raw.find("怎么样")!=raw.npos || raw.find("还记得")!=raw.npos || raw.find("那份")!=raw.npos;
        if (query || revision) { if (!natural.empty()) natural+=' '; natural+=part; }
    };
    std::size_t from=0;
    std::string_view quote;
    for (std::size_t i=0;i<text.size();) {
        const auto tail=text.substr(i);
        if (!quote.empty()) {
            if (tail.starts_with(quote)) {i+=quote.size();quote={};} else ++i;
            continue;
        }
        const auto opening=leading(tail,{"“","「","『","\""});
        if (!opening.empty()) {
            quote=opening=="“" ? "”" : opening=="「" ? "」" : opening=="『" ? "』" : "\"";
            i+=opening.size();
            continue;
        }
        const auto sep=leading(tail,{"，","。","；","？","！","但是","不过","但","而是",",",";","?","!","\n"});
        if (sep.empty()) {++i; continue;}
        clause(text.substr(from,i-from),sep=="？" || sep=="?"); i+=sep.size(); from=i;
    }
    clause(text.substr(from),false);
    scope.revises=revision || !scope.excluded.empty();
    const bool answer=supplement && (!scope.positive.empty() || !natural.empty() || uncertain);
    if (!(scope.revises || literal || requested_more || (continuing && uncertain) || answer)) return {};
    if (!natural.empty()) { if (!scope.positive.empty()) scope.positive+=' '; scope.positive+=natural; }
    if (std::ranges::any_of(scope.excluded,[&](const auto& name){return name.empty() || name==scope.positive;}))
        scope.positive.clear();
    if (!scope.positive.empty()) scope.mode=target;
    else if (requested_more || (continuing && uncertain)) {
        scope.mode=clarify;
        scope.continue_previous=!uncertain && !scope.revises;
    }
    else scope.mode=stop;
    return scope;
}
// 对象及限定项须完整覆盖正向名词组，一个局部字、条件或未经确认的扩展不能指向另一对象。
bool MainMessages::LookupScope::allows(const std::vector<std::string>& topics,bool registered_objects) const {
    if (mode==ordinary) return true;
    if (mode!=target || topics.empty()) return false;
    auto remaining=std::string_view(positive);
    for (const auto& word:topics) {
        if (word.empty() || !remaining.starts_with(word)) return false;
        if (!registered_objects) for (const auto& no:excluded)
            if (!no.empty() && (word.find(no)!=word.npos || no.find(word)!=no.npos)) return false;
        remaining.remove_prefix(word.size());
        if (remaining.starts_with("的")) remaining.remove_prefix(std::string_view("的").size());
        while (remaining.starts_with(' ')) remaining.remove_prefix(1);
    }
    return remaining.empty();
}
// 在模型取得新输入的装配边界替换检索范围，普通补充仍可沿原查询提供缺少的条件。
// 步骤：读取新接纳的原话 → 区分换题及普通补充 → 失效已取代的材料与原件资格。
void MainMessages::update_lookup() {
    const auto& turn=app_.conversation().current_;
    if (!turn) return;
    for (const auto& input:turn->inputs()) {
        if (input.message<=lookup_input_ || (input.state!=agent::InputState::waiting && input.state!=agent::InputState::submitted)) continue;
        lookup_input_=input.message;
        const auto text=std::string_view(input.text);
        auto next=LookupScope::read(text,true);
        if (next.continue_previous && (lookup_.mode==LookupScope::target || (search_result_ && unresolved_comparison_topics_.empty()))) continue;
        if (!unresolved_comparison_topics_.empty()) {
            // “原对象就是新称呼”只认上次真正查过的完整词，不从转述里另猜对象。
            if (next.mode==LookupScope::ordinary && text.starts_with(unresolved_comparison_topics_.front())) {
                const auto tail=text.substr(unresolved_comparison_topics_.front().size());
                if (!leading(tail,{"就是","是","指的是"}).empty()) next=LookupScope::read(tail,true);
            }
            if (comparison_ambiguous_ && !reports_other(text) && (text.starts_with("是") || next.mode==LookupScope::ordinary)) {
                auto answer=text;
                if (answer.ends_with("。")) answer.remove_suffix(std::string_view("。").size());
                if (answer.starts_with("是")) answer.remove_prefix(std::string_view("是").size());
                // 此时只能补充已询问对象的完整条件；保留原定位词，整句转述不能拆作新对象词。
                if (!answer.empty() && answer.size()<=160) {
                    next.mode=LookupScope::target;
                    next.positive.clear();
                    for (const auto& term:unresolved_comparison_topics_) next.positive+=term+" ";
                    next.positive+=answer;
                }
            }
        }
        if (next.mode==LookupScope::ordinary) continue;
        lookup_=std::move(next);
        ++lookup_revision_;
        lookup_revised_=true;
        search_result_.reset();
        unresolved_comparison_topics_.clear();
        lookup_themes_.reset();
        tone_read_.reset();
        tone_pending_.reset();
        resume_context_current_=false;
        tone_context_current_=false;
    }
}
}
