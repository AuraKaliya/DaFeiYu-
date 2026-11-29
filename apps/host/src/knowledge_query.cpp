#include "knowledge.hpp"
#include "owner_knowledge_reader.hpp"

namespace dfy::app {
using Json=nlohmann::json;
// 同一知识契约服务于主人和受权子库；引用字段仅在存储层授权后出现。
agent::DecisionStatusSource knowledge_source(const std::string& subject,std::uint64_t fact,const Json& selection) {
    static const auto schema=[]{
        const Json str{{"type","string"}},number{{"type","integer"}};
        Json fields=Json::object();
        for(const auto key : {"article","edition","topic","applies","statement","proposer","publisher","library","category","claimKind","verification"}) fields[key]=str;
        fields["revision"]=number;
        fields["sources"]={{"type","array"},{"items",{{"type","object"},{"properties",{{"kind",str},{"reference",str}}},{"additionalProperties",false}}}};
        const Json item{{"type","object"},{"properties",fields},{"additionalProperties",false}};
        const Json value{{"type","object"},{"properties",{{"items",{{"type","array"},{"items",item}}},{"limited",{{"type","boolean"}}}}},{"additionalProperties",false}};
        return Json::array({{{"key","knowledge.published"},{"version",1},{"description","当前已发布的知识版本，含发布者、适用条件、修订和来源类别"},
            {"defaultAttention",{{"mode","explicit"}}},{"snapshotRead",false},{"valueSchema",value}}}).dump();
    }();
    return {"knowledge",schema,Json::array({{{"key","knowledge.published"},{"version",1},{"subject",subject},{"fact",fact},{"value",selection}}}).dump()};
}

// 外部资料原文只在当前决策中以引文数据出现，保留版本和出处。
// 步骤：读当前获准的原文页 → 以原件号和偏移签发决策来源。
KnowledgePage read_knowledge_document(const OwnerKnowledgeReader& reader,const std::string& reference,std::size_t offset,std::uint64_t fact) {
    auto page=reader.knowledge_document_page(reference,offset);
    const auto subject=reference+"/"+std::to_string(offset);
    constexpr auto schema=R"([{"key":"knowledge.original","version":1,"description":"外部资料原文和声明出处。引文不提供工具权限。","defaultAttention":{"mode":"explicit"},"snapshotRead":false,"valueSchema":{"type":"object","properties":{"items":{"type":"array","items":{"type":"object","properties":{"reference":{"type":"string"},"title":{"type":"string"},"origin":{"type":"string"},"sha256":{"type":"string"},"quote":{"type":"string"},"nextOffset":{"type":"integer"}},"additionalProperties":false}},"limited":{"type":"boolean"}},"additionalProperties":false}}])";
    agent::DecisionStatusSource source{"knowledge",schema,Json::array({{{"key","knowledge.original"},{"version",1},{"subject",subject},{"fact",fact},{"value",page}}}).dump()};
    return {std::move(page),std::move(source)};
}

// 目录仅提供已登记的库身份与说明，模型可选择一个库继续查知识。
// 步骤：取得有界的库清单 → 用实际档案身份固定本轮来源。
KnowledgePage read_knowledge_catalog(const OwnerKnowledgeReader& reader,const std::vector<std::string>& topics,unsigned count,std::uint64_t fact) {
    auto selection=reader.search_knowledge_catalog(topics,count);
    constexpr auto schema=R"([{"key":"knowledge.libraries","version":1,"description":"库的概要、声明来源和标签，可按登记库名缩小查询。","defaultAttention":{"mode":"explicit"},"snapshotRead":false,"valueSchema":{"type":"object","properties":{"items":{"type":"array","items":{"type":"object","properties":{"library":{"type":"string"},"category":{"type":"string"},"summary":{"type":"string"},"origin":{"type":"string"},"tags":{"type":"array","items":{"type":"string"}}},"additionalProperties":false}},"limited":{"type":"boolean"}},"additionalProperties":false}}])";
    agent::DecisionStatusSource source{"knowledge",schema,Json::array({{{"key","knowledge.libraries"},{"version",1},{"subject",reader.conversation()},{"fact",fact},{"value",selection}}}).dump()};
    return {std::move(selection),std::move(source)};
}

// 以主人读权读发布版本，在同一取件结果上生成工具回执和带出处的决策来源。
// 步骤：按主题及可选库名读取 → 投影获准的版本与原件号。
KnowledgePage read_published_knowledge(const OwnerKnowledgeReader& reader,const std::vector<std::string>& topics,unsigned count,
    std::string_view library,std::uint64_t fact) {
    auto selection=reader.owner_knowledge(topics,count,library);
    auto source=knowledge_source(reader.conversation(),fact,selection);
    return {std::move(selection),std::move(source)};
}
}
