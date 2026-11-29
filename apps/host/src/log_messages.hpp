#pragma once
#include <nlohmann/json.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace dfy::app {
// 功能所有者在写入器的锁内登记事件，每个句柄索引一份宿主拥有的定义。
class LogMessages {
  public:
    // 登记事件名、版本、等级、含义和字段描述，重复定义复用原句柄。
    std::uint64_t define(std::string type, const nlohmann::json& definition);
    // 依登记结构检查数据并制作可独立离线解析的事件。
    nlohmann::json message(std::uint64_t handle, const nlohmann::json& content) const;
  private:
    std::vector<nlohmann::json> definitions_;
};
}
