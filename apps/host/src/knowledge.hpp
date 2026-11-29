#pragma once
#include <dafeiyu/decision_status.hpp>
#include <nlohmann/json.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dfy::app {
class OwnerKnowledgeReader;
// 检索值用于产生简短工具回执，签发的独立来源交给模型决策。
using KnowledgePage = std::pair<nlohmann::json,agent::DecisionStatusSource>;
// 将已按当前读者裁定的知识发布版本投影为独立的宿主状态。
agent::DecisionStatusSource knowledge_source(const std::string& subject,std::uint64_t fact,const nlohmann::json& selection);
// 查指定外部资料页，并以原件版本和偏移标识该页证据。
KnowledgePage read_knowledge_document(const OwnerKnowledgeReader& reader,const std::string& reference,std::size_t offset,std::uint64_t fact);
// 查库的概要与来源，将返回的库名交给主人随后选读。
KnowledgePage read_knowledge_catalog(const OwnerKnowledgeReader& reader,const std::vector<std::string>& topics,unsigned count,std::uint64_t fact);
// 读取仍获准的已发布版及出处，并绑定到当前档案。
KnowledgePage read_published_knowledge(const OwnerKnowledgeReader& reader,const std::vector<std::string>& topics,unsigned count,
    std::string_view library,std::uint64_t fact);
}
