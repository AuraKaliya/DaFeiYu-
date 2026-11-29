#pragma once
#include <nlohmann/json_fwd.hpp>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace dfy::app {
// 仅借给主人私聊的知识查询；存储所有者保留档案及连接的寿命。
class OwnerKnowledgeReader {
  public:
    // 返回给目录与条目快照标记来源的稳定档案身份。
    virtual const std::string& conversation() const noexcept = 0;
    // 按主题、库名、出处或标签返回少量库说明。
    virtual nlohmann::json search_knowledge_catalog(const std::vector<std::string>& topics,unsigned count) const = 0;
    // 在指定库或整个档案中检索仍获准的发布版。
    virtual nlohmann::json owner_knowledge(const std::vector<std::string>& topics,unsigned count,std::string_view library) const = 0;
    // 按完整原件号和字节偏移读取一页当前可用资料。
    virtual nlohmann::json knowledge_document_page(const std::string& reference,std::size_t offset) const = 0;
  protected:
    // 借用方不能经读口释放底层档案。
    ~OwnerKnowledgeReader() = default;
};
}
