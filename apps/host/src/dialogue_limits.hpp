#pragma once
#include <cstddef>

namespace dfy::app {
// 主对话、队列及面板快照共用正文预算，管道帧另计 JSON 编码开销。
inline constexpr std::size_t dialogue_text_limit = 1024*1024;
inline constexpr std::size_t dialogue_queue_limit = 8;
inline constexpr std::size_t dialogue_queue_byte_limit = 2*dialogue_text_limit;
inline constexpr std::size_t dialogue_display_byte_limit = 2*1024*1024;
}
