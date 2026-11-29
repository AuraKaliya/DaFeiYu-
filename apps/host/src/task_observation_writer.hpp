#pragma once
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <vector>

namespace dfy::app {
// 运行结算写入任务证据并撤下受反证影响的知识，调用方只在提交后通知读者。
class TaskObservationWriter {
  public:
    // 同一来源的记录只提交一次，成功后返回本次撤下的知识条目标识。
    virtual std::vector<std::string> record(const nlohmann::json& task) = 0;
  protected:
    // 接口借用同一档案连接，由档案所有者销毁。
    ~TaskObservationWriter() = default;
};
}
