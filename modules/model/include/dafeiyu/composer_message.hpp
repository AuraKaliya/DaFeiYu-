#pragma once
#include <string>
#include <string_view>

namespace dfy::model {
inline constexpr std::string_view composer_prefix="\x1e" "DFY-COMPOSER/1\n";
// 为已结算消息生成可读摘要，保留原话与附件名称，原件仍按原消息号查询。
std::string composer_summary(const std::string& content);
}
