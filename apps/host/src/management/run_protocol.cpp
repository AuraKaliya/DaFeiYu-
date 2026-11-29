#include "run_protocol.hpp"
#include <nlohmann/json.hpp>
#include <charconv>
#include <stdexcept>
#include <utility>

namespace dfy::management {
// 读取完整非零十进制身份，保留 64 位精度。
std::uint64_t run_id_part(const nlohmann::json& value) {
    const auto& text = value.get_ref<const std::string&>();
    std::uint64_t id = 0;
    const auto result = std::from_chars(text.data(),text.data()+text.size(),id);
    if (result.ec != std::errc{} || result.ptr != text.data()+text.size() || !id)
        throw std::invalid_argument("UI: invalid run identity");
    return id;
}

// 在在线本体和离线容器之间共用管理信封及运行过滤条件的校验。
RequestHeader request_header(const nlohmann::json& request) {
    if (!request.is_object() || request.at("version") != "1") throw std::invalid_argument("management: invalid protocol");
    RequestHeader header{request.at("request").get_ref<const std::string&>(),request.at("type").get_ref<const std::string&>()};
    if (header.id.empty() || header.id.size()>64) throw std::invalid_argument("management: invalid request identity");
    header.reads_run = header.type=="state.read" && (request.size()==4 || request.size()==6) && request.at("topic")=="run";
    if (header.reads_run && request.size()==6) {
        header.session = run_id_part(request.at("session"));
        header.turn = run_id_part(request.at("turn"));
    }
    return header;
}

// 用接纳请求时的身份发布运行快照。
nlohmann::json RequestHeader::run_reply(bool available, nlohmann::json run) const {
    return {{"event","state.snapshot"},{"version","1"},{"topic","run"},{"request",id},{"available",available},{"run",std::move(run)}};
}

// 沿在线协议校验公开读取，其他操作要求常驻本体接纳。
nlohmann::json disconnected_reply(const nlohmann::json& request) {
    const auto header = request_header(request);
    if (header.reads_run) return header.run_reply(false,nullptr);
    throw std::runtime_error("management: host unavailable");
}
}
