#pragma once
#include "resident_watch.hpp"
#include "local_pipe.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <nlohmann/json_fwd.hpp>

namespace dfy::app { class SoftwareLog; }
namespace dfy::management {
struct ResidentConnection { std::string instance, client; std::shared_ptr<ResidentWatch> watch; bool read_lanes=false; };
// 在原管道交换仍存活时绑定实例、客户端与可跨越后台退出的观察句柄。
ResidentConnection connect_resident(const std::filesystem::path& profile, const std::string& definition);
// 将有效启动目录和配置路径编码为连接双方可核对的启动标识。
std::string startup_identity(const std::filesystem::path& model, const std::filesystem::path& packages,
    const std::filesystem::path& trace = {});
// 通过本地通道发送受版本约束的请求，拒绝、断连及超时以异常返回。
nlohmann::json resident_request(const std::filesystem::path& profile, nlohmann::json request, PipeLane lane = PipeLane::ordered);
// 按原实例申请退出，将提交和实际 IPC 回执分别关联到同一个退出操作。
nlohmann::json request_stop(const std::filesystem::path& profile, const std::string& instance,
    std::string_view client, app::SoftwareLog* log);
}
