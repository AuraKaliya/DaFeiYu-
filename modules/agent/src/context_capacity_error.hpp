#pragma once
#include <stdexcept>

namespace dfy::agent {
// 仅表示宿主组装的上下文超出保留或送模预算，兼容原有长度异常捕获。
class ContextCapacityExceeded final : public std::length_error {
  public:
    using std::length_error::length_error;
};
}
