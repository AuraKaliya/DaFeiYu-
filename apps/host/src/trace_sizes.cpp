#include "trace_read.hpp"
#include <dafeiyu/model_messages.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <map>

namespace dfy::app {
namespace {
using Json=nlohmann::json;

// 可选字段缺失或所在记录类型不符时保持未知，允许查看早期 Trace。
const Json& field(const Json& row,std::string_view key) {
    static const Json absent=nullptr;
    const auto it=row.find(key);
    return it==row.end() ? absent : *it;
}

// 统计三个原始字符串的 UTF-8 字节并保留原序号，便于定位最大的完整或部分定义。
// 步骤：读取实际工具字段 → 标记缺失的字段与合计 → 按已知体积降序排列。
Json tool_sizes(const Json& tools) {
    if (!tools.is_array()) return nullptr;
    auto definitions=Json::array();
    std::size_t total=0,incomplete=0;
    for(const auto& tool:tools) {
        Json item{{"index",definitions.size()},{"name",nullptr}};
        std::size_t bytes=0,missing=0;
        for(const std::string key:{"name","description","parameters"}) {
            const auto* text=field(tool,key).get_ptr<const std::string*>();
            if (!text) {item[key+"Bytes"]=nullptr; ++missing; continue;}
            item[key+"Bytes"]=text->size();
            bytes+=text->size();
            // 正常工具标识可定位原件；畸形字段不能成为输出正文的途径。
            if (key=="name" && !text->empty() && text->size()<=64 &&
                text->find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")==text->npos) item["name"]=*text;
        }
        item["knownFieldBytes"]=bytes;
        item["definitionBytes"]=missing ? Json(nullptr) : Json(bytes);
        total+=bytes;
        incomplete+=missing!=0;
        definitions.push_back(std::move(item));
    }
    std::stable_sort(definitions.begin(),definitions.end(),[](const auto& a,const auto& b){return a.at("knownFieldBytes")>b.at("knownFieldBytes");});
    return {{"count",tools.size()},{"knownFieldBytes",total},{"incompleteDefinitions",incomplete},{"definitions",std::move(definitions)}};
}

// 按与消息逐项对齐的来源计算正文大小，旧档和错位数组均不根据角色猜测来源。
// 步骤：检查来源数组 → 汇总各来源的实际 content 与缺失 → 输出有界来源标签。
Json message_sizes(const Json& messages,const Json& evidence) {
    if (!messages.is_array()) return nullptr;
    const bool aligned=evidence.is_array() && evidence.size()==messages.size();
    struct Counts {std::size_t count=0,bytes=0,missing=0;};
    std::map<std::string,Counts> sources;
    std::size_t total=0,missing=0;
    for(std::size_t i=0;i<messages.size();++i) {
        std::string source="unattributed";
        if(aligned) {
            const auto* label=field(evidence.at(i),"source").get_ptr<const std::string*>();
            if(label) source=model::parse_source(*label) ? *label : "unrecognized";
        }
        auto& group=sources[source];
        ++group.count;
        if(const auto* content=field(messages.at(i),"content").get_ptr<const std::string*>()) {
            group.bytes+=content->size();
            total+=content->size();
        } else {++group.missing; ++missing;}
    }
    auto by_source=Json::object();
    for(const auto& [source,group]:sources) by_source[source]={{"count",group.count},{"knownContentBytes",group.bytes},{"missingContent",group.missing}};
    return {{"count",messages.size()},{"knownContentBytes",total},{"missingContent",missing},{"bySource",std::move(by_source)},
        {"sourceEvidence",aligned ? "aligned" : evidence.is_array() ? "misaligned" : "missing"}};
}
}

// 保留识别本次准备工作的数字身份与已记录请求总量，统计输入时不需要供应商编码器。
Json prepared_request_sizes(const Json& record) {
    const auto& input=field(record,"input");
    Json out{{"kind","request_sizes"},{"unit","utf8_bytes"},{"tools",tool_sizes(field(input,"tools"))},
        {"messages",message_sizes(field(input,"messages"),field(record,"messageEvidence"))}};
    for(const auto key:{"seq","session","run","step","attempt","wireBytes"}) {
        const auto& value=field(record,key);
        out[key]=value.is_number_unsigned() ? value : Json(nullptr);
    }
    return out;
}
}
