#pragma once
#include <dafeiyu/log_abi_v2.h>
#include <functional>
#include <string_view>

namespace dfy::plugins {
// 由应用持有写入服务，每次调用显式传入来自当前实例的包名或代次。
struct PluginLogSink {
    std::function<uint64_t(std::string_view,std::string_view)> define;
    std::function<bool(uint64_t,uint64_t,const dfy_v2_log_context&,std::string_view)> submit;
};
}
