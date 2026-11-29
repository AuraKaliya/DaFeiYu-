#include "host_state.hpp"
#include <algorithm>

namespace dfy::plugins {
namespace {
// 只借用本次调用的有界 UTF-8 串，JSON 正文交给写入器按已登记定义检查。
std::string_view payload(dfy_v2_string_view value) {
    if (!value.data || !value.length || value.length>8192) throw std::invalid_argument("log: invalid payload");
    return {value.data,static_cast<std::size_t>(value.length)};
}

// 在当前实例的作用域登记定义，重复声明复用宿主句柄。
// 步骤：验证服务和原包 → 固定事件定义 → 签发原代次下的句柄。
dfy_v2_status DFY_V2_CALL define_log(dfy_v2_string_view definition, dfy_v2_handle* output, dfy_v2_error* error) noexcept {
    if (output) *output={};
    return detail::boundary(error,[&](auto& host) -> dfy_v2_status {
        if (!output) return DFY_V2_INVALID_ARGUMENT;
        if (!host.log.define) return DFY_V2_UNSUPPORTED;
        const auto key=host.log.define(host.log_package,payload(definition));
        if (!key) return DFY_V2_FAILED;
        if (std::ranges::find(host.log_keys,key)==host.log_keys.end()) host.log_keys.push_back(key);
        *output={host.log_owner,key,1};
        return DFY_V2_OK;
    });
}

// 验证句柄来自原实例后，把内容和可选上下文同步交给宿主复制。
dfy_v2_status DFY_V2_CALL submit_log(dfy_v2_handle key, const dfy_v2_log_context* context,
    dfy_v2_string_view content, dfy_v2_error* error) noexcept {
    return detail::boundary(error,[&](auto& host) -> dfy_v2_status {
        if (!host.log.submit) return DFY_V2_UNSUPPORTED;
        if (key.domain!=host.log_owner || key.generation!=1 ||
            std::ranges::find(host.log_keys,key.id)==host.log_keys.end()) return DFY_V2_INVALID_HANDLE;
        const dfy_v2_log_context empty{};
        return host.log.submit(key.id,host.log_owner,context ? *context : empty,payload(content)) ? DFY_V2_OK : DFY_V2_FAILED;
    });
}
}

// 返回静态函数表，具体所有者在每次调用时由宿主绑定确定。
const dfy_v2_log_api& detail::log_api() {
    static const dfy_v2_log_api api{{sizeof(dfy_v2_log_api),DFY_V2_LOG_VERSION},define_log,submit_log};
    return api;
}

// 在插件创建前固定功能归属和接纳接口，日志服务可缺省。
void HostServices::enable_log(PluginLogSink sink, std::string package, uint64_t owner) {
    state_->require_owner();
    if (!sink.define || !sink.submit || !owner || package.empty() || state_->log.define)
        throw std::invalid_argument("host: invalid log service");
    state_->log=std::move(sink);
    state_->log_package=std::move(package);
    state_->log_owner=owner;
}
}
