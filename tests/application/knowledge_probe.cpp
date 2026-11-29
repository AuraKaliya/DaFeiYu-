#include "knowledge_probe.hpp"
#include "application_commands.hpp"
#include "main_messages.hpp"
#include <dafeiyu/digest.hpp>
#include <fstream>
#include <sstream>
#include <type_traits>

namespace dfy::tests {
using task_memory::require;
// 一般持有档案的调用者不能取得仅授权给主聊天的知识读口。
static_assert(!std::is_convertible_v<app::MessageStore*,const app::OwnerKnowledgeReader*>);
// 使用实际接收的原件号，保留语料中独立指定的错误身份。
std::string KnowledgeProbe::resolve(const std::string& alias) const {
    const auto found=references.find(alias); return found==references.end() ? alias : found->second;
}
// 逐版核对受权文本及证据种类，子会话不能收到私人的原件地址。
void KnowledgeProbe::verify(const Json& items,const Json& wanted,bool owner) const {
    require(items.size()==wanted.size() && items.dump().size()<=2048,"knowledge result size");
    for(std::size_t i=0;i<wanted.size();++i) {
        const auto& v=items[i]; const auto& w=wanted[i];
        for(const auto key : {"article","edition","revision","applies","statement","proposer","library","category","claimKind","verification"}) if (w.contains(key))
            require(v.at(key)==w.at(key),std::string("incorrect publication ")+key);
        require(v.at("publisher")==w.value("publisher",std::string{"owner"}),"unexpected publisher");
        const auto& sources=v.at("sources"); require(sources.size()==w.at("kinds").size(),"wrong number of knowledge sources");
        for(std::size_t j=0;j<sources.size();++j) {
            require(sources[j].at("kind")==w.at("kinds")[j] && sources[j].contains("reference")==owner,"private knowledge reference or wrong source");
            if (w.contains("refs") && owner) require(sources[j].at("reference")==resolve(w.at("refs")[j]),"wrong original");
        }
    }
}
// 走主聊天决策、工具和实际投递，不通过测试专用存储入口制造草案。
void KnowledgeProbe::chat(app::Application& host,const Json& input,unsigned id) {
    row=input; step=0; reply.clear(); document_text.clear(); host.main_messages()->terminal("kb"+std::to_string(id),"请按原来的依据核对这份做法。");
    task_memory::drain(host); require(!reply.empty(),"owner did not receive knowledge answer"); row=nullptr;
}
// 区分提出草案、读到发布版和真正发布三种动作。
model::Response KnowledgeProbe::answer(const model::Request& input) {
    for(const auto& ignored:row.value("without",Json::array())) for(const auto& message:input.messages)
        require(message.content.find(ignored.get<std::string>())==std::string::npos,"another archive or withdrawn material in model history");
    const auto& terms=row.at("topics");
    if (row.contains("openSource") && step<2)
        require(input.messages.back().content.find(R"("key":"knowledge.original")")==std::string::npos,"external source arrived without a query");
    // 从实际回复给出的续读位置沿同一原件发起下一次固定查回。
    const auto open_source=[&](std::size_t offset)->model::Response {
        Json args{{"topics",{resolve(row.at("openSource").at("ref"))}},{"view","knowledge_source"},{"need","single"},{"count",1},{"offset",offset}};
        return {{model::Role::assistant,"",{{"source-"+std::to_string(step),"memory_search",args.dump()}}},model::FinishReason::tool_calls};
    };
    if (++step==1) {
        require(std::ranges::any_of(input.tools,[](const auto& t){return t.name=="knowledge_propose";}) &&
            std::ranges::none_of(input.tools,[](const auto& t){return t.name=="knowledge_publish";}),"wrong owner chat authority");
        Json topics=Json::array(); for(const auto& term : terms) topics.push_back(resolve(term));
        Json search{{"topics",topics},{"view",row.value("view",std::string{"knowledge"})},{"need","multiple"},{"count",row.value("count",3)}};
        if (row.contains("offset")) search["offset"]=row.at("offset");
        return {{model::Role::assistant,"",{{"find","memory_search",search.dump()}}},model::FinishReason::tool_calls};
    }
    if (step==2) {
        const auto status=Json::parse(input.messages.back().content);
        const auto& samples=status.at("items");
        const auto kind=row.value("sample",std::string{"knowledge.published"});
        const auto found=std::ranges::find_if(samples,[&](const auto& s){return s.at("key")==kind;});
        if(row.contains("rejected")) {
            const auto receipt=std::ranges::find_if(input.messages.rbegin(),input.messages.rend(),[](const auto& m){return m.role==model::Role::tool;});
            require(found==samples.end() && receipt!=input.messages.rend() && receipt->content.find(row.at("rejected").get<std::string>())!=std::string::npos,
                "foreign reference was accepted"); reply="没有本档案的原件。"; return {{model::Role::assistant,reply}};
        }
        require(found!=samples.end(),"expected knowledge source missing"); const auto& items=found->at("value").at("items");
        if (kind=="knowledge.published") verify(items,row.at("expect"),true);
        if (kind=="memory.comparisons") verify_comparison(items);
        if (row.contains("originals")) {
            const auto& expected=row.at("originals"); require(expected.size()==items.size(),"wrong number of restored originals");
            for(std::size_t i=0;i<items.size();++i) require(items[i].at("reference")==resolve(expected[i].at("ref")) &&
                items[i].at("quote")==expected[i].at("text"),"restored identity or quotation changed");
        }
        if (row.contains("capture")) {
            const auto& save=row.at("capture"); references[save.at("alias").get<std::string>()]=items.at(0).at(save.at("field").get<std::string>());
        }
        if (row.contains("draft")) {
            auto draft=row.at("draft");
            for(auto& ref : draft.at("sources")) ref=resolve(ref);
            return {{model::Role::assistant,"",{{"offer","knowledge_propose",draft.dump()}}},model::FinishReason::tool_calls};
        }
        if (row.contains("observation")) {
            require(std::ranges::any_of(input.tools,[](const auto& tool){return tool.name=="knowledge_observe";}),"missing observation tool");
            auto observation=row.at("observation"); observation["reference"]=resolve(observation.at("reference"));
            return {{model::Role::assistant,"",{{"observe","knowledge_observe",observation.dump()}}},model::FinishReason::tool_calls};
        }
        if (row.contains("selectLibrary")) {
            require(items==row.at("catalog") && items.dump().size()<=2048,"wrong library catalog");
            Json query{{"topics",{row.at("selectLibrary")}},{"view","knowledge"},{"need","multiple"},{"count",3}};
            return {{model::Role::assistant,"",{{"chosen-library","memory_search",query.dump()}}},model::FinishReason::tool_calls};
        }
        if (row.contains("openSource")) return open_source(0);
    } else {
        const auto receipt=std::ranges::find_if(input.messages.rbegin(),input.messages.rend(),[](const auto& m){return m.role==model::Role::tool;});
        const auto state=row.value("state",std::string{row.contains("openSource") || row.contains("selectLibrary") ? "ready" : "recorded"});
        require(receipt!=input.messages.rend() && receipt->content.find(state)!=std::string::npos,"wrong tool outcome");
        if (row.contains("selectLibrary")) {
            const auto& status=Json::parse(input.messages.back().content);
            const auto& samples=status.at("items");
            const auto found=std::ranges::find_if(samples,[](const auto& s){return s.at("key")=="knowledge.published";});
            require((found!=samples.end())==(state=="ready"),"wrong knowledge scope after catalog lookup");
            if (found!=samples.end()) verify(found->at("value").at("items"),row.at("expect"),true);
        }
        if (row.contains("openSource") && state!="ready")
            require(input.messages.back().content.find(R"("key":"knowledge.original")")==std::string::npos,"unauthorized source was projected");
        if (row.contains("openSource") && state=="ready") {
            const auto status=Json::parse(input.messages.back().content);
            const auto& samples=status.at("items");
            const auto found=std::ranges::find_if(samples,[](const auto& s){return s.at("key")=="knowledge.original";});
            require(found!=samples.end(),"source page was not projected");
            const auto& page=found->at("value").at("items");
            const auto& spec=row.at("openSource"),&item=page.at(0);
            const auto original=spec.at("text").get<std::string>()+std::string(spec.value("padding",0u),'x');
            require(found->at("subject")==resolve(spec.at("ref"))+"/"+std::to_string(document_text.size()),
                "source evidence lost its document or byte offset");
            require(page.size()==1 && page.dump().size()<=2048 && item.at("reference")==resolve(spec.at("ref")) &&
                item.at("title")==spec.at("title") && item.at("origin")==spec.at("origin") && item.at("sha256")==platform::sha256(original),"wrong document evidence");
            document_text+=item.at("quote").get<std::string>();
            if (item.contains("nextOffset")) {
                require(item.at("nextOffset")==document_text.size() && document_text.size()<original.size(),"wrong source page boundary");
                return open_source(document_text.size());
            }
            require(document_text==original,"document pages did not reproduce the original bytes");
        }
        if (row.contains("saveArticle")) {
            constexpr std::string_view delimiter="\noutput:\n";
            const auto first=receipt->content.find(delimiter); require(first!=std::string::npos,"missing observation result");
            const auto result=Json::parse(receipt->content.substr(first+delimiter.size()));
            require(result.at("created")==true,"observation was not published");
            references[row.at("saveArticle").get<std::string>()]=result.at("article");
        }
    }
    reply="已经按来源核对。"; return {{model::Role::assistant,reply}};
}
// 管理权限来自真实命令入口，失败操作必须拒绝，正文及修订可通过主人审阅结果复核。
void KnowledgeProbe::admin(app::Application& host,const Json& input,const std::filesystem::path& directory) {
    auto cmd=input.at("command").get<std::string>();
    for(auto it=references.rbegin();it!=references.rend();++it)
        if(auto p=cmd.find(it->first);p!=cmd.npos) cmd.replace(p,it->first.size(),it->second);
    std::string bytes;
    if (input.contains("file")) {
        const auto path=std::filesystem::absolute(directory/"external source.md");
        std::ofstream fixture(path,std::ios::binary|std::ios::trunc);
        bytes=input.at("file").get<std::string>()+std::string(input.value("padding",0u),'x');
        require(static_cast<bool>(fixture<<bytes),"cannot prepare the external source");
        const auto encoded=path.u8string();
        cmd+=" \""+std::string(encoded.begin(),encoded.end())+"\"";
    }
    std::ostringstream out,err;
    try { app::application_command(host,cmd,out,err); }
    catch(const std::invalid_argument&) {require(input.value("deny",false),"valid administrative action rejected: "+cmd); return;}
    require(!input.value("deny",false),"administrative action should have failed");
    if (!cmd.starts_with("/knowledge ")) return;
    const auto result=Json::parse(out.str());
    if (input.contains("result"))
        for (const auto& [key,value] : input.at("result").items())
            require(result.at(key)==(value.is_string() ? Json(resolve(value)) : value),"wrong administrative outcome");
    if (input.contains("save")) {
        references[input.at("save").get<std::string>()]=result.at("reference").get<std::string>();
        require(result.at("sha256")==platform::sha256(bytes),"incorrect document digest");
    }
    if (input.contains("document")) {
        for (const auto& [key,value] : input.at("document").items()) require(result.at(key)==value,"incorrect original document");
        require(result.at("sha256")==platform::sha256(result.at("text").get<std::string>()),"document digest changed");
    }
    if (input.contains("libraries")) require(result.at("libraries")==input.at("libraries"),"incorrect library catalog");
    if (input.contains("revision")) require(result.at("revision")==input.at("revision"),"wrong publication revision");
    if (input.contains("inspect")) {
        const auto& item=result.at("editions").at(0);
        for(const auto& [k,v] : input.at("inspect").items())
            require(item.at(k)==(v.is_string() ? Json(resolve(v)) : v),"incorrect audit detail "+k);
        if (item.value("evidenceUnavailable",false)) require(!item.contains("statement") && !item.contains("check"),"revoked content in review");
    }
}
}
