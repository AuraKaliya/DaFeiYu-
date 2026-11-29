#include "plugin_logging.hpp"
#include "software_log.hpp"
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
// 将已限制大小的 JSON 文本转换为对象，非法输入按 ABI 参数错误返回。
nlohmann::json object(std::string_view text) {
    auto value=nlohmann::json::parse(text,nullptr,false);
    if (!value.is_object()) throw std::invalid_argument("log: JSON object required");
    return value;
}
// 检查工作与来源身份的字节长度和字符，避免把原消息正文作为标识写盘。
std::string_view token(dfy_v2_string_view field) {
    if (!field.length) return {};
    if (!field.data || field.length>128) throw std::invalid_argument("log: invalid context length");
    std::string_view value(field.data,static_cast<std::size_t>(field.length));
    if (value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.:-")!=value.npos)
        throw std::invalid_argument("log: invalid context identifier");
    return value;
}
}
// 将跨 DLL 的借用数据立即复制到写入器，记录器先退出时返回未接纳。
// 步骤：按原包登记定义 → 核对当前工作与来源 → 提交后归还借用。
plugins::PluginLogSink plugin_logging(std::weak_ptr<SoftwareLog> weak) {
    return {[weak](std::string_view package,std::string_view spec) -> uint64_t {
        const auto log=weak.lock();
        return log ? log->define("plugin."+std::string(package),object(spec)) : 0;
    },[weak](uint64_t key,uint64_t owner,const dfy_v2_log_context& origin,std::string_view data) {
        const auto log=weak.lock();
        if (!log) return false;
        SoftwareFields fields{.session=origin.session,.turn=origin.turn,.plugin_instance=owner,
            .step=origin.step,.attempt=origin.attempt,.invocation=origin.invocation,.work=token(origin.work),
            .trigger_kind=token(origin.trigger_kind),.trigger_event=token(origin.trigger_event),.trigger_id=token(origin.trigger_id)};
        if ((!fields.trigger_kind.empty() && fields.trigger_kind!="active" && fields.trigger_kind!="passive") ||
            fields.trigger_kind.empty()!=fields.trigger_event.empty() || (fields.trigger_kind.empty() && !fields.trigger_id.empty()))
            throw std::invalid_argument("log: incomplete trigger");
        return log->submit(key,object(data),fields);
    }};
}
}
