#pragma once
#include <dafeiyu/model_messages.hpp>
#include <dafeiyu/model_config.hpp>
#include <nlohmann/json.hpp>
#include <functional>

namespace dfy::model {
// 将真人预输入还原为供应商内容块，二进制文档保留原字节至传输阶段。
nlohmann::json attachment_content(const Message& message);
// 将本次请求所需的二进制文档交给供应商，用其实际签发的文件号组装消息。
void resolve_documents(nlohmann::json& body,const Config& config,
    const std::function<std::string(const std::string&,const std::string&)>& upload);
}
