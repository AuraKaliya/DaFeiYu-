#pragma once
#include <dafeiyu/run_identity.hpp>
#include <filesystem>
#include <iosfwd>
#include <optional>

namespace dfy::app {
// 解析终端中的正整数身份，保留进程内的完整位宽。
runtime::DomainId trace_id(const std::filesystem::path& value);
enum class TraceReview { records, request_sizes };
// 只读列出运行、打印指定运行原件，或汇总当步请求体积，缺尾时保留早期事实。
void review_trace(const std::filesystem::path& file, std::optional<agent::RunId> run, std::ostream& output,TraceReview mode=TraceReview::records);
// 用已录制的响应和工具退出离线重跑一轮直接运行。
void replay_trace(const std::filesystem::path& file, agent::RunId run, std::ostream& output);
}
