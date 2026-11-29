#pragma once
#include <filesystem>
#include <cstdint>
#include <string>
#include <functional>
#include <iosfwd>
#include <nlohmann/json_fwd.hpp>
#include <span>

namespace dfy::app {
// 返回原生路径的 UTF-8 表示，供命令参数与机器可读位置共用。
std::string log_path_text(const std::filesystem::path& path);
// 逐段扫描选定软件日志，将已确认完整行、原文件和物理行号交给调用方，并返回覆盖范围。
nlohmann::json scan_software_logs(const std::filesystem::path& source,
    const std::function<void(const std::filesystem::path&,std::uint64_t,const nlohmann::json&)>& visit);
// 从软件日志关联同一宿主内的一次回合，输出阶段原行和可核实的耗时。
int query_log_turn(std::span<const std::filesystem::path> args,std::ostream& out);
// 解析软件日志查询选项并输出 JSONL 匹配、范围与缺口；损坏或无法打开时返回非零。
int query_software_log(std::span<const std::filesystem::path> args,std::ostream& out);
}
