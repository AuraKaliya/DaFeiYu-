#pragma once
#include <cstdint>
#include <string>
#include <nlohmann/json_fwd.hpp>

namespace dfy::management {
// 借用原请求的操作与身份，公开运行查询可带指定会话和回合。
struct RequestHeader {
    const std::string& id;
    const std::string& type;
    bool reads_run = false;
    std::uint64_t session = 0, turn = 0;
    // 将读取结果关联原请求号，未连接的探针沿用同一应答格式。
    nlohmann::json run_reply(bool available, nlohmann::json run) const;
};
// 校验外层协议、请求身份及公开运行查询所选的回合。
RequestHeader request_header(const nlohmann::json& request);
// 按运行查询的既有语法解析完整的非零十进制身份。
std::uint64_t run_id_part(const nlohmann::json& value);
// 离线容器只发布不可用的公开运行快照。
nlohmann::json disconnected_reply(const nlohmann::json& request);
}
