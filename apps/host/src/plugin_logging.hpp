#pragma once
#include <dafeiyu/plugin_log.hpp>
#include <memory>

namespace dfy::app {
class SoftwareLog;
// 为已启用写入器的应用生成弱绑定回调，原生插件无法替换所属包名。
plugins::PluginLogSink plugin_logging(std::weak_ptr<SoftwareLog> log);
}
