#include "main_messages.hpp"
#include "task_reflection.hpp"
#include "knowledge.hpp"
#include "application.hpp"
#include <algorithm>
#include <ranges>
#include <tuple>
#include <utility>

namespace dfy::app {
using Json = nlohmann::json;
// 按工具执行的实际结果返回回执，区分写入、只读与拒绝。
std::unique_ptr<agent::ToolWork> MainMessages::memory_receipt(Json value, agent::ToolEffect effect, bool ok) {
    return agent::completed_tool({ok,effect,value.dump(),ok ? agent::ToolError::none : agent::ToolError::failed});
}
namespace {
// 冻结有序的本轮证据；工具回执与普通会话历史只记录查询结果的数量。
agent::DecisionStatusSource matches_source(std::string_view subject, std::uint64_t turn, const Json& result) {
    static const auto schema = [] {
        Json fields = Json::object();
        for (const auto key : {"reference","topic","source","quote"}) fields[key] = {{"type","string"}};
        fields["utcMs"] = {{"type","integer"}};
        for (const auto key : {"standing","conclusion","latestReference","previousReference"}) fields[key] = {{"type","string"}};
        fields["mentions"] = {{"type","integer"}};
        fields["nextOffset"] = {{"type","integer"}};
        Json item{{"type","object"},{"properties",fields},{"required",{"reference","topic","source","quote","utcMs"}},{"additionalProperties",false}};
        Json value{{"type","object"},{"properties",{{"items",{{"type","array"},{"items",item}}},{"limited",{{"type","boolean"}}},
            {"reviewDue",{{"type","string"}}}}},
            {"required",{"items","limited"}},{"additionalProperties",false}};
        return Json::array({{{"key","memory.matches"},{"version",2},{"description","获准的原话及有依据的复盘结论，按匹配顺序列出"},
            {"defaultAttention",{{"mode","explicit"}}},{"snapshotRead",false},{"valueSchema",value}}}).dump();
    }();
    return {"memory",schema,Json::array({{{"key","memory.matches"},{"version",2},{"subject",subject},{"fact",turn},{"value",result}}}).dump()};
}

// 只交付主题、次数与原件索引，深查仍需本轮调用原件读取。
agent::DecisionStatusSource theme_source(std::string_view profile,std::uint64_t turn,const Json& result) {
    static const auto schema=[] {
        const Json string{{"type","string"}};
        const Json item{{"type","object"},{"properties",{{"topic",string},{"mentions",{{"type","integer"}}},
            {"references",{{"type","array"},{"items",string}}}}},{"additionalProperties",false}};
        const Json value{{"type","object"},{"properties",{{"items",{{"type","array"},{"items",item}}},
            {"limited",{{"type","boolean"}}}}},{"additionalProperties",false}};
        return Json::array({{{"key","memory.themes"},{"version",1},{"description","主人的经历主题和原件索引。与当前来信相关时，可按号深查。"},
            {"defaultAttention",{{"mode","explicit"}}},{"snapshotRead",false},{"valueSchema",value}}}).dump();
    }();
    return {"memory",schema,Json::array({{{"key","memory.themes"},{"version",1},{"subject",profile},{"fact",turn},{"value",result}}}).dump()};
}

// 浅查后只允许展开刚选出的原件，不能借一次索引开启其他任意查询。
bool can_open_theme(const Json& sample,const std::vector<std::string>& topics) {
    if (sample.at("key")!="memory.themes" || topics.empty() || topics.size()>3) return false;
    const auto& items=sample.at("value").at("items");
    return std::ranges::all_of(topics,[&](const auto& reference){
        return std::ranges::any_of(items,[&](const auto& item){
            const auto& refs=item.at("references"); return std::find(refs.begin(),refs.end(),Json(reference))!=refs.end();
        });
    });
}

// 原件续页只接受刚送达的同一编号与下一段位置。
bool next_source_page(const Json& sample,std::string_view key,const std::string& reference,std::size_t offset) {
    if (sample.at("key").get_ref<const std::string&>()!=key) return false;
    const auto& items=sample.at("value").at("items");
    return items.size()==1 && items.front().at("reference")==reference &&
        items.front().contains("nextOffset") && items.front().at("nextOffset")==offset;
}

// 从刚查到的知识版打开引用原件，随后只沿原件签发的下一页位置续读。
bool can_open_document(const Json& sample,const std::string& reference,std::size_t offset) {
    if (sample.at("key")=="knowledge.published" && !offset) {
        return std::ranges::any_of(sample.at("value").at("items"),[&](const auto& item){
            return std::ranges::any_of(item.at("sources"),[&](const auto& source){
                return source.at("kind")=="external_document" && source.at("reference")==reference;
            });
        });
    }
    return next_source_page(sample,"knowledge.original",reference,offset);
}

// 只认刚送达目录中的完整库名，库名相同的其他条目不参与本次检索。
bool can_open_library(const Json& sample,const std::vector<std::string>& topics) {
    return sample.at("key")=="knowledge.libraries" && topics.size()==1 &&
        std::ranges::any_of(sample.at("value").at("items"),[&](const auto& item){return item.at("library")==topics.front();});
}

// 让模型读到当前查、停、问的范围裁定，只有在原话明确约束检索时才装配。
agent::DecisionStatusSource lookup_source(std::string_view next,const std::string& subject,std::uint64_t revision) {
    static const auto schema=Json::array({{{"key","memory.lookup_scope"},{"version",1},{"description",
        "主人本轮的检索要求。search_target 只查当前正向目标；stop 停止调查，不必追问；ask_target 只澄清需要继续查的对象。"},
        {"defaultAttention",{{"mode","explicit"}}},{"snapshotRead",false},{"valueSchema",{{"type","object"},
        {"properties",{{"next",{{"type","string"}}}}},{"required",{"next"}},{"additionalProperties",false}}}}}).dump();
    return {"memory",schema,Json::array({{{"key","memory.lookup_scope"},{"version",1},{"subject",subject},{"fact",revision},
        {"value",{{"next",next}}}}}).dump()};
}

// 私有语气材料只能用于本步决策，历史状态查阅不再展开。
agent::DecisionStatusSource tone_source(std::string_view key,std::string_view description,Json value,
    std::initializer_list<const char*> text_fields) {
    Json fields{{"message",{{"type","integer"}}},{"reference",{{"type","string"}}}};
    for (const auto name : text_fields) fields[name]={{"type","string"}};
    Json schema{{"key",key},{"version",1},{"description",description},{"defaultAttention",{{"mode","explicit"}}},
        {"snapshotRead",false},{"valueSchema",{{"type","object"},{"properties",std::move(fields)},{"additionalProperties",false}}}};
    auto subject=value.at("reference").get<std::string>();
    if (value.contains("state")) subject+="/"+value.at("state").get<std::string>();
    Json sample{{"key",key},{"version",1},{"subject",subject},{"fact",value.at("message")},{"value",std::move(value)}};
    return {"memory",Json::array({std::move(schema)}).dump(),Json::array({std::move(sample)}).dump()};
}
}

// 将语义判断交给主 Agent，以工具契约说明长期价值、当轮用途和排除情形。
void MainMessages::register_memory_tools() {
    reply_tools_->add({"main/memory_note",app_.mailbox_host().identity,3,{"memory_note",
        "主人直接陈述可复用的长期偏好、持续约束、未来承诺、影响后续安排的经历或对这些事实的更正时，选简短稳定的主题，"
        "摘录当前原话中的依据 excerpt。通常只收录主人确认且未来仍有用的原话。涉及拒绝保存、敏感秘密、转述、猜测或寒暄时直接交谈。"
        "收录对象是当前整条真人原话，混有不宜保存的内容时跳过。仅在收到 saved 回执后确认收录。"
        "回执含 reviewDue 表示已有同主题原件，宜用 memory_search 的 originals 对照。同一事项才复盘，主题相同本身不足以合并。"
        "主人直接纠正已送达回复的语气时，用 kind=correction 和 tone，reply 逐字摘录所指回复。仅纠正当前这次用 one_time，"
        "所指明确但范围不清用 unconfirmed。语境足以界定下次适用的场合时可直接用 ongoing，写短提示 hint 和基于现有原话的 reason。"
        "项目进度用默认 condition=progress，正式验收场合用 accepted。主人私聊随口分享小烦恼、希望自然接话时用 casual_share，"
        "reason 说明所指回复和主人原话怎样支持这个用途。draft 表示已保留、待整理。"
        "新反馈明确补足范围时，先查本轮待定原件，再填 tone.prior，可省略 reply。转述、泛泛评价和表达来源不清时直接交谈。",
        R"({"type":"object","properties":{"topic":{"type":"string"},"excerpt":{"type":"string"},"kind":{"type":"string","enum":["preference","constraint","commitment","event","correction"]},"scope":{"type":"string","enum":["ongoing","one_time","unconfirmed","private"]},"tone":{"type":"object","properties":{"reply":{"type":"string"},"hint":{"type":"string"},"reason":{"type":"string"},"condition":{"type":"string","enum":["progress","accepted","casual_share"]},"prior":{"type":"string"}},"additionalProperties":false}},"required":["topic","excerpt","kind","scope"],"additionalProperties":false})"},
        true,true,{},{},1,512,true},[this](const agent::ToolInvocation& call){return consider_memory(call);});
    reply_tools_->add({"main/memory_search",app_.mailbox_host().identity,15,{"memory_search",
        "主人私聊缺少以往约定、偏好或个人事实时查，通常每轮一次。topics 填一至三个主题词，可用同义措辞。"
        "need=single 时 count 取一，multiple 按需取至多三条。常识 general、已有依据 context_sufficient 和寒暄可直接回应。"
        "回执报告命中与限制，获准材料见下一步宿主快照。分页沿同一原件把 nextOffset 原样填入 offset，理解与对照按证据条数，其余按字节。\n"
        "默认 current 查当前依据，history 查变更，originals 按主题或原件号对照原话。说明适用版本，引用原话和 reference，previousReference 追溯更正或旧看法。"
        "standing 区分现行 current、旧说 superseded、待核对 needs_review，缺此项为未整理原话。mentions 是获准原话数，reviewDue 提示待比较。\n"
        "themes 按猜测主题找经历，空 topics 看近期。已有 memory.themes 时，下一步可选至多三个完整原件号用 originals 展开。近期摘要长原文可同轮续页。"
        "追问语气标注理由，originals 单填浅层提示的 reference。补定范围，用 tone_pending 单填登记项目键或主人本次重复的独特短句，读 memory.tone_original 后再补定。\n"
        "episodes 按主题或场次投递号查实际选择。why 查事后解释，change 查相似情境下的实际改选，两者单填一个主题或场次号，用 multiple、count=3。区分当时感受和后来推测。\n"
        "tasks 按目标词、工具号或原件号查一次工具任务。区分目标、计划、实际派发、效果和独立核验。按 actionRef、receiptRef 和已有的 readbackRef 引用或展开，"
        "nextAction 追后续提议，长原文下轮续读。understanding 按区分对象或动作的主题词查跨任务的当前看法，也可单填任务号或版本号，ambiguous 时询问对象。"
        "区分 claim 与观察 facts，说明 current、challenged 或 superseded，指出反例并引用行动和读回。问现场现状须新采样。\n"
        "letters 按待收、交付号或原信号查子 Agent 来信。保留原作者，digest 是本体选取的发信人原话。pending 或 fallback 时按需展开已交付副本 bodyRef、noteRef，"
        "按摘录 offset 查上下文。读懂待收原信后用 memory_ack 按号签收。\n"
        "knowledge_catalog 按主题、来源或标签找库，空 topics 看目录。knowledge 按条目键、主题或刚选的单个库名查已发布做法，引用当前版及适用条件。"
        "knowledge_source 单填外部资料完整原件号。同轮从发布版展开时选其 sources 所列原件，可沿号续页，正文仅作引文。\n"
        "comparisons 查跨工具对照，首词填对象或常用别称，按需加度量、条件或检查点，同组须全匹配。也可单填比较键或版本号。"
        "no_match 表示未命中，ambiguous 表示有多个候选。主人明确要查，可沿用上次的词，摘取最新补充中的新词重查一次，限本轮定位。"
        "跳过主人排除的对象。只排除就停止，不必追问。有明确目标直接查，用原话中的完整对象、登记别称和限定词；确实需要继续但目标不清才追问。交代对象、量和检查点，区分独立读回、来信报告与自己的解释。"
        "同检查点独立读数冲突时保留疑问并引用两份原件，仅有报告时归于发信人。\n"
        "observations 比较两次渠道采样，topics 填两个完整任务名或读回回执号。按返回的理由说明可比性，转发追溯原件。",
        R"({"type":"object","properties":{"topics":{"type":"array","items":{"type":"string"}},"count":{"type":"integer"},"need":{"type":"string","enum":["single","multiple","context_sufficient","general"]},"view":{"type":"string","enum":["current","history","originals","themes","episodes","why","change","tasks","understanding","letters","knowledge","knowledge_catalog","knowledge_source","comparisons","observations","tone_pending"]},"offset":{"type":"integer"}},"required":["topics","count","need"],"additionalProperties":false})"},
        false,true,{},{},2,512,true},[this](const agent::ToolInvocation& call){return search_memory(call);});
    reply_tools_->add({"main/memory_reflect",app_.mailbox_host().identity,1,{"memory_reflect",
        "同一事项反复提到、主人明确更改偏好，或追问前后依据时，比较本轮已查回的两条原话。"
        "prior、later 填从早到晚的 reference，两段 excerpt 各取相应原话中保留适用条件的完整意思，已整理的依据沿用其 conclusion。"
        "同一件事的重述选 confirms；明确替代旧约定选 replaces。不同事项、临时例外或矛盾未明时保持分开，需要时追问。",
        R"({"type":"object","properties":{"prior":{"type":"string"},"later":{"type":"string"},"priorExcerpt":{"type":"string"},"laterExcerpt":{"type":"string"},"relation":{"type":"string","enum":["confirms","replaces"]}},"required":["prior","later","priorExcerpt","laterExcerpt","relation"],"additionalProperties":false})"},
        true,true,{},{},3,512,true},[this](const agent::ToolInvocation& call){return reflect_memory(call);});
}

// 只按当前主人原话核实模型引用的片段，临时或未确认的判断不产生长期索引。
std::unique_ptr<agent::ToolWork> MainMessages::consider_memory(const agent::ToolInvocation& call) {
    const auto args = Json::parse(call.call.arguments);
    const bool tone=args.contains("tone");
    if (!tone && args.at("scope")!="ongoing")
        return memory_receipt({{"state","skipped"}},agent::ToolEffect::not_applied);
    const auto excerpt = args.at("excerpt").get<std::string>();
    if (!owner_memory_turn_ || parent_.first!=call.attempt.step.run ||
        excerpt.find_first_not_of(" \r\n\t")==excerpt.npos || excerpt.size()>2048)
        return memory_receipt({{"state","invalid_source"}},agent::ToolEffect::not_applied,false);
    const auto ref = store_->conversation()+"/"+std::to_string(parent_.second);
    Json receipt{{"state","saved"},{"reference",ref}};
    try {
        const auto kind = args.at("kind").get<std::string>();
        if (tone) {
            if (kind!="correction") throw std::invalid_argument("tone: correction required");
            const auto prior=args.at("tone").find("prior");
            if (prior!=args.at("tone").end() && (!tone_read_ || *prior!=*tone_read_ || call.attempt.step.sequence<=search_step_))
                throw std::invalid_argument("tone: original has not been read in this turn");
            const auto feedback=store_->note_tone(parent_.second,args);
            if (feedback.at("state")=="skipped") return memory_receipt(feedback,agent::ToolEffect::not_applied);
            tone_pending_=feedback.at("reference").get<std::string>();
            tone_due_|=feedback.at("state")=="draft";
            memory_revision_=store_->memory_revision();
            return memory_receipt(feedback,agent::ToolEffect::applied);
        }
        const auto result = store_->change_memory(ref,args.at("topic").get<std::string>(),excerpt,kind);
        memory_revision_ = result.revision;
        if (result.review_due) receipt["reviewDue"] = kind=="correction" ? "correction" : "compare";
    } catch (const std::invalid_argument&) {
        return memory_receipt({{"state","invalid_source"}},agent::ToolEffect::not_applied,false);
    }
    return memory_receipt(std::move(receipt),agent::ToolEffect::applied);
}

// 按实际受众和本轮额度签发检索，允许浅层引用进入同回合的深查。
// 步骤：核对当轮来源及续读资格 → 按视图取件并签发同一页来源 → 发布证据并交付简要回执。
std::unique_ptr<agent::ToolWork> MainMessages::search_memory(const agent::ToolInvocation& call) {
    if (!owner_memory_turn_ || tone_read_)
        return memory_receipt({{"state","unavailable"}},agent::ToolEffect::not_applied,false);
    const auto args = Json::parse(call.call.arguments);
    try {
        const auto topics = args.at("topics").get<std::vector<std::string>>();
        const auto view = args.value("view",std::string{"current"});
        // 已接纳的修订可以制止尚未执行的旧请求，扩大范围须等新原话实际进入下一次模型装配。
        const auto& active=app_.conversation().current_;
        if (active && active->run_id()==call.attempt.step.run) {
            for (const auto& input:std::views::reverse(active->inputs())) {
                if (input.message<=lookup_input_) break;
                if (input.state!=agent::InputState::waiting) continue;
                const auto pending=LookupScope::read(input.text,true);
                if (pending.mode==LookupScope::stop)
                    return memory_receipt({{"state","stopped"}},agent::ToolEffect::not_applied);
                if (pending.mode==LookupScope::clarify && !pending.continue_previous)
                    return memory_receipt({{"state","needs_target"}},agent::ToolEffect::not_applied);
                if (pending.revises)
                    return memory_receipt({{"state","input_updated"}},agent::ToolEffect::not_applied);
            }
        }
        if (lookup_.mode==LookupScope::stop || lookup_.mode==LookupScope::clarify)
            return memory_receipt({{"state",lookup_.mode==LookupScope::stop ? "stopped" : "needs_target"}},agent::ToolEffect::not_applied);
        const bool document=view=="knowledge_source";
        const bool exact_text=view=="originals" && topics.size()==1 && topics.front().find('/')!=std::string::npos;
        const bool page_text=exact_text && args.contains("offset");
        if (document && (topics.size()!=1 || (args.contains("offset") && args.at("offset")<0)))
            throw std::invalid_argument("knowledge: one original reference and a nonnegative offset required");
        const auto offset = args.value("offset",std::size_t{});
        std::string_view library="";
        bool disclosed=lookup_themes_ && view=="originals" && !args.contains("offset") &&
            can_open_theme(Json::parse(lookup_themes_->samples).at(0),topics);
        if (search_result_) {
            const auto prior=Json::parse(search_result_->samples).at(0);
            const bool catalog_selection=view=="knowledge" && can_open_library(prior,topics);
            const bool linked=catalog_selection ||
                (document && can_open_document(prior,topics.front(),offset)) ||
                (page_text && next_source_page(prior,"memory.matches",topics.front(),offset)) ||
                (view=="originals" && !args.contains("offset") && can_open_theme(prior,topics));
            if (!linked || call.attempt.step.sequence<=search_step_)
                return memory_receipt({{"state","unavailable"}},agent::ToolEffect::not_applied,false);
            if (catalog_selection) library=topics.front();
            disclosed=linked && view!="comparisons";
        }
        if (!disclosed && (!lookup_.allows(topics,view=="comparisons") || (lookup_.mode==LookupScope::target && topics.size()>1 && view!="comparisons")))
            return memory_receipt({{"state","outside_scope"}},agent::ToolEffect::not_applied,false);
        const auto& need = args.at("need");
        if (need=="context_sufficient" || need=="general")
            return memory_receipt({{"state","skipped"}},agent::ToolEffect::not_applied);
        const auto& count = args.at("count");
        if (count<=0) return memory_receipt({{"state","invalid_query"}},agent::ToolEffect::not_applied,false);
        const unsigned limit = need=="single" ? 1u : 3u;
        const bool own = view=="episodes" || view=="why" || view=="change";
        const auto take = count>=limit ? limit : count.get<unsigned>();
        if (args.contains("offset") && ((!document && !page_text && view!="tasks" && view!="understanding" && view!="letters" && view!="comparisons") || args.at("offset")<0))
            throw std::invalid_argument("memory: invalid offset");
        if (view=="tone_pending") {
            if (topics.size()!=1) throw std::invalid_argument("tone: one project or quoted phrase required");
            tone_read_=store_->unclear_tone(topics.front(),parent_.second);
            search_step_=call.attempt.step.sequence;
            const bool found=!tone_read_->empty();
            return memory_receipt({{"state",found ? "ready" : "no_match"},{"count",found ? 1 : 0},{"limited",false}},agent::ToolEffect::not_applied);
        }
        if (exact_text && !page_text && !store_->tone_original(topics.front()).is_null()) {
            tone_read_=topics.front();
            search_step_=call.attempt.step.sequence;
            return memory_receipt({{"state","ready"},{"count",1},{"limited",false}},agent::ToolEffect::not_applied);
        }
        // 每个视图在同一分支取回获准材料并签发来源，工具回执共用该页的数量和限制。
        const auto turn = call.attempt.step.run.sequence;
        const auto& profile = store_->conversation();
        Json result;
        agent::DecisionStatusSource source;
        // 主人明确排除实际目标后收回本轮展开资格，下一步模型只需确认停止。
        const auto stop_lookup=[&] {
            lookup_.mode=LookupScope::stop;
            ++lookup_revision_;
            search_result_.reset();
            lookup_themes_.reset();
            return memory_receipt({{"state","stopped"}},agent::ToolEffect::not_applied);
        };
        if (document) {
            std::tie(result,source) = read_knowledge_document(*store_,topics.front(),offset,turn);
        } else if (view=="knowledge_catalog") {
            std::tie(result,source) = read_knowledge_catalog(*store_,topics,take,turn);
        } else if (view=="knowledge") {
            std::tie(result,source) = read_published_knowledge(*store_,topics,take,library,turn);
        } else if (view=="themes") {
            result = store_->search_memory_themes(topics,take);
            source = theme_source(profile,turn,result);
        } else if (view=="observations") {
            result = store_->compare_observations(topics);
            source = observation_source(turn,result);
        } else if (view=="comparisons") {
            auto found=store_->search_cases(topics,take,offset,lookup_.excluded);
            if (!found) return stop_lookup();
            result=std::move(*found);
            source = case_source(call.attempt.step,result);
        } else if (view=="letters") {
            result = store_->search_letters(topics,take,offset);
            source = letter_source(turn,result);
        } else if (view=="understanding") {
            result = store_->search_understandings(topics,take,offset);
            source = understanding_source(turn,result);
        } else if (view=="tasks") {
            result = store_->search_tasks(topics,take,offset);
            source = task_source(turn,result);
        } else if (own) {
            result = store_->search_experience(topics,take,view);
            source = experience_source(turn,result);
        } else if (page_text) {
            result = store_->recent_original(topics.front(),offset);
            if (result.is_null()) result = {{"items",Json::array()},{"limited",false}};
            source = matches_source(topics.front()+"/"+std::to_string(offset),turn,result);
        } else {
            result = store_->search_memory(topics,take,view);
            if (exact_text && result.at("items").empty()) {
                auto original = store_->recent_original(topics.front());
                if (!original.is_null()) result = std::move(original);
            }
            source = matches_source(profile,turn,result);
        }

        if (view!="comparisons" && !lookup_.excluded.empty()) for (const auto& item:result.at("items")) {
            const auto name=item.value("topic",std::string{});
            if (std::ranges::any_of(lookup_.excluded,[&](const auto& denied){return !denied.empty() && name.find(denied)!=name.npos;}))
                return stop_lookup();
        }
        const auto size = result.at("items").size();
        unresolved_comparison_topics_.clear();
        comparison_ambiguous_=view=="comparisons" && result.value("ambiguous",false);
        if (view=="comparisons" && !offset && !size && result.at("limited")==false) unresolved_comparison_topics_=topics;
        search_result_ = std::move(source);
        search_step_ = call.attempt.step.sequence;
        return memory_receipt({{"state",size ? "ready" : result.value("ambiguous",false) ? "ambiguous" : result.at("limited")==true ? "limited" : "no_match"},
            {"count",size},{"limited",result.at("limited")}},agent::ToolEffect::not_applied);
    } catch (const std::invalid_argument&) {
        return memory_receipt({{"state","invalid_query"}},agent::ToolEffect::not_applied,false);
    }
}

// 限制比较到本轮检索给出的原件，写盘时按当前授权重新验证引用和版本。
std::unique_ptr<agent::ToolWork> MainMessages::reflect_memory(const agent::ToolInvocation& call) {
    const auto args = Json::parse(call.call.arguments);
    if (!owner_memory_turn_ || !search_result_ || call.attempt.step.sequence<=search_step_)
        return memory_receipt({{"state","unseen_evidence"}},agent::ToolEffect::not_applied,false);
    const auto samples = Json::parse(search_result_->samples);
    if (samples.at(0).at("key")!="memory.matches")
        return memory_receipt({{"state","unseen_evidence"}},agent::ToolEffect::not_applied,false);
    const auto& items = samples.at(0).at("value").at("items");
    for (const auto key : {"prior","later"})
        if (std::none_of(items.begin(),items.end(),[&](const auto& item){return item.at("reference")==args.at(key);}))
            return memory_receipt({{"state","unseen_evidence"}},agent::ToolEffect::not_applied,false);
    try {
        store_->reflect_memory(args);
    } catch (const std::invalid_argument&) {
        return memory_receipt({{"state","invalid_comparison"}},agent::ToolEffect::not_applied,false);
    }
    return memory_receipt({{"state","reviewed"},{"relation",args.at("relation")},{"prior",args.at("prior")},{"later",args.at("later")}},
        agent::ToolEffect::applied);
}

// 将管理操作提交到同一持久身份；撤权后停止可能带有旧正文的在途私聊。
void MainMessages::change_memory(std::string_view identity, const std::optional<std::string>& topic, std::int64_t command_message) {
    const auto result = store_->change_memory(identity,topic,{},{},command_message);
    memory_revision_ = result.revision;
    if (result.changed && !topic) {
        app_.subagents().invalidate_memory(0,result.reference);
        reflection_->interrupt();
        search_result_.reset();
        unresolved_comparison_topics_.clear();
        tone_read_.reset();
        tone_pending_.reset();
        if (app_.conversation().busy() && owner_memory_turn_) app_.conversation().cancel();
    }
}

// 主人修改指定分身授权时，先事务写盘，再封住读过旧授权的运行与模型答复。
void MainMessages::grant_avatar(const std::string& plugin,const std::string& channel,const std::string& account,int access,std::string_view source) {
    const auto id=store_->grant_avatar(plugin,{plugins::MemoryPreset::avatar,account,channel},access,source);
    if (id) app_.subagents().invalidate_memory(id);
}

// 保存已核实的整理提议；存储暂时失败时保留待办供下次恢复。
void MainMessages::settle_tone() {
    if (!tone_due_) return;
    try { store_->settle_tones(); tone_due_=false; }
    catch (const std::runtime_error&) {
        storage_failed();
        retry_at_=std::chrono::steady_clock::now()+std::chrono::milliseconds(250);
    }
}

// 按需展开优先，其次保留当前反馈或装配一条浅层记忆，普通私聊只提供候选。
// 步骤：按号复核查证材料 → 核对待整理反馈 → 查询并投影当前语境的浅层材料。
std::optional<agent::DecisionStatusSource> MainMessages::tone_projection(std::string_view prompt,bool first_decision) const {
    if (tone_read_) {
        if (tone_read_->empty()) return {};
        auto evidence=store_->tone_original(*tone_read_);
        if (!evidence.is_null()) return tone_source("memory.tone_original","获准的纠正原话，已整理时附标注理由。",std::move(evidence),
            {"state","quote","reason","replyReference","basisReference","basisQuote","rewriteReference"});
        return {};
    }
    if (tone_pending_) {
        auto evidence=store_->tone_original(*tone_pending_,true);
        if (!evidence.is_null()) return tone_source("memory.tone_pending","本轮待整理的主人语气反馈，先用于本次回复。",std::move(evidence),
            {"state","excerpt"});
    }
    auto evidence=tone_context_current_ ? store_->tone_for(prompt,tone_recall_,first_decision) : Json(nullptr);
    if (evidence.is_null()) return {};
    if (evidence.contains("project"))
        return tone_source("memory.tone","当前汇报语境适用的语气偏好。本轮明确要求优先，按需查原文或理由。",std::move(evidence),
            {"project","condition","hint"});
    return tone_source("memory.tone_candidate","仅在本轮语境符合适用条件时采用的语气候选。本轮明确请求优先，用途不明时暂缓采用。需要原文或理由时按号查证。",
        std::move(evidence),{"condition","hint"});
}

// 将获准原话及接续任务作为带来源的数据，沿正式决策尾注和上下文预算送模。
// 步骤：按受众及修订隔离历史、投递和快照 → 固定私聊所选原件 → 在送模前逐步采样。
void MainMessages::prepare_memory(agent::RunOptions& options, DialogueAudience audience, const std::string& prompt) {
    reflection_->interrupt();
    search_result_.reset();
    unresolved_comparison_topics_.clear();
    tone_read_.reset();
    tone_pending_.reset();
    tone_context_current_=true;
    resume_context_current_=true;
    owner_memory_turn_ = audience==DialogueAudience::owner;
    lookup_=owner_memory_turn_ ? LookupScope::read(prompt) : LookupScope{};
    lookup_revised_=false;
    lookup_input_=0;
    ++lookup_revision_;
    lookup_themes_.reset();
    if (owner_memory_turn_) settle_tone();
    memory_revision_ = store_->memory_revision();
    if (!memory_revision_ && !reply_tools_ && audience!=DialogueAudience::private_task && memory_binding_=="main") return;
    auto& status = *options.decision_status;
    if (memory_revision_) status.binding = std::string(owner_memory_turn_ ? "main/owner/" : "main/other/") + std::to_string(memory_revision_);
    // 任务从独立上下文起步；主人可接着追问刚退出的任务，房间和撤权后的新修订另起上下文。
    const auto task_prefix = "main/task/"+std::to_string(std::max<std::int64_t>(1,memory_revision_))+"/";
    if (audience==DialogueAudience::private_task || (owner_memory_turn_ && incoming_task_ && incoming_task_->owner_only)) {
        const auto previous = app_.conversation().status();
        status.binding = task_prefix+std::to_string(previous ? previous->turn+1 : 1);
    } else if (owner_memory_turn_ && memory_binding_.starts_with(task_prefix)) status.binding = memory_binding_;
    if (memory_binding_ != status.binding) {
        const auto previous = app_.conversation().status();
        clear_context(previous ? previous->turn : 0);
        memory_binding_ = status.binding;
    }
    constexpr std::string_view prefix = "回想 ";
    if (!owner_memory_turn_) return;
    const auto recent=prepare_recent_context(options);
    auto check=incoming_task_ && incoming_task_->check_live ? prepare_resume_check(options,incoming_task_->reference,incoming_task_->message) : nullptr;
    const bool theme_lookup=reply_tools_ && !incoming_task_ && !incoming_memory_ && !prompt.empty() && prompt.size()<=2048 &&
        !prompt.starts_with(prefix) && !memory_capture_topic(prompt) && !memory_revocation_reference(prompt);
    status.sample = [channel=weak_from_this(),other=std::move(status.sample),task=incoming_task_,prompt,recent,theme_lookup,
        check=std::move(check),first_decision=true]() mutable {
        auto sources = other ? other() : std::vector<agent::DecisionStatusSource>{};
        const auto current = channel.lock();
        if (!current) return sources;
        current->update_lookup();
        const auto mode=current->lookup_.mode;
        if (mode!=LookupScope::ordinary) {
            const auto next=mode==LookupScope::target ? "search_target" : mode==LookupScope::stop ? "stop" : "ask_target";
            sources.push_back(lookup_source(next,current->store_->conversation(),current->lookup_revision_));
        }
        if (auto notice=current->inbox_notice()) sources.push_back(std::move(*notice));
        if (current->search_result_) sources.push_back(*current->search_result_);
        else if (task && current->resume_context_current_) {
            if (auto selected=current->resumed_task_source(task->reference,task->message)) sources.push_back(std::move(*selected));
        }
        if (check && current->resume_context_current_) if (auto reading=check()) sources.push_back(std::move(*reading));
        if (first_decision && recent)
            if (auto restored=current->restored_recent_context()) sources.push_back(std::move(*restored));
        if (first_decision && theme_lookup && (mode==LookupScope::ordinary || mode==LookupScope::target)) {
            const auto& positive=mode==LookupScope::target ? current->lookup_.positive : prompt;
            const auto themes=current->store_->search_memory_themes({},1,positive);
            if (!themes.at("items").empty() && current->lookup_.allows({themes.at("items").front().at("topic").get<std::string>()})) {
                current->lookup_themes_=theme_source(current->store_->conversation(),current->store_->watermark(),themes);
                sources.push_back(*current->lookup_themes_);
            }
        }
        if (auto tone=current->tone_projection(prompt,std::exchange(first_decision,false))) sources.push_back(std::move(*tone));
        return sources;
    };
    std::string selector;
    if (incoming_memory_) selector = store_->conversation()+"/"+std::to_string(*incoming_memory_);
    else if (prompt.starts_with(prefix) && prompt.size()<=prefix.size()+128) selector = lookup_.mode==LookupScope::target ? lookup_.positive : prompt.substr(prefix.size());
    else return;
    if (lookup_.mode!=LookupScope::ordinary && !lookup_.allows({selector})) return;
    const auto original = store_->recall_memory(selector);
    if (!original) return;

    static const auto schema = [] {
        Json properties = Json::object();
        for (const auto key : {"conversation","message","reference","source","submission","quote"})
            properties[key] = {{"type","string"}};
        return Json::array({{{"key","memory.original"},{"version",2},{"description","已收录并获准在主人私聊引用的原话；reference 可查回或撤权"},{"snapshotRead",false},
            {"defaultAttention",{{"mode","explicit"}}},{"valueSchema",{{"type","object"},{"properties",properties},
            {"required",{"conversation","message","reference","source","submission","quote"}},{"additionalProperties",false}}}}}).dump();
    }();
    const auto utc = original->envelope.value("sourceUtcMs",original->utc_ms);
    const auto identity = store_->conversation()+"/"+std::to_string(original->id);
    const Json value{{"conversation",store_->conversation()},{"message",std::to_string(original->id)},
        {"reference",identity},{"source",original->source},{"submission",original->submission},{"quote",original->envelope.at("text")}};
    agent::DecisionStatusSource memory{"memory",schema,Json::array({{{"key","memory.original"},{"version",2},
        {"subject",store_->conversation()},{"fact",original->id},{"sampledUtcMs",utc},{"value",value}}}).dump()};
    status.sample = [channel=weak_from_this(),revision=memory_revision_,identity,other=std::move(status.sample),memory=std::move(memory)] {
        const auto current = channel.lock();
        if (!current || (current->memory_revision_!=revision && !current->store_->recall_memory(identity)))
            throw std::logic_error("memory: access changed");
        auto sources = other ? other() : std::vector<agent::DecisionStatusSource>{};
        if (!current->lookup_revised_) sources.push_back(memory);
        return sources;
    };
}
}
