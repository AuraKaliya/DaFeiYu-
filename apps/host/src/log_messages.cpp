#include "log_messages.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dfy::app {
namespace {
using Json = nlohmann::json;
// 标识符的字符集限于稳定的功能名、事件名和字段名。
bool identifier(const std::string& value) {
    return !value.empty() && value.size() <= 128 &&
        value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == value.npos;
}

// 叶子类型后的问号表示可缺省，已提供的值仍按原类型校验。
std::string_view scalar(const Json& kind) {
    if (!kind.is_string()) throw std::invalid_argument("log: scalar type required");
    std::string_view value=kind.get_ref<const std::string&>();
    if (value.ends_with('?')) value.remove_suffix(1);
    return value;
}

// 递归校验有界的字段定义，叶子固定为标识符、整数、布尔或有界文本。
void validate_fields(const Json& fields, unsigned depth) {
    if (!fields.is_object() || depth > 4 || fields.size() > 32) throw std::invalid_argument("log: invalid field schema");
    for (const auto& [name,kind] : fields.items()) {
        if (!identifier(name) || name.find('.') != name.npos) throw std::invalid_argument("log: invalid field name");
        if (kind.is_object()) validate_fields(kind,depth+1);
        else {
            const auto type=scalar(kind);
            if (type!="token" && type!="integer" && type!="number" && type!="boolean" && type!="text")
                throw std::invalid_argument("log: unknown field type: "+name);
        }
    }
}

// 按登记的完整结构检查本次取值，指出第一个不匹配的字段。
void validate_values(const Json& schema, const Json& content) {
    if (!content.is_object()) throw std::invalid_argument("log: object required");
    for (const auto& [name,value] : content.items()) {
        if (!schema.contains(name)) throw std::invalid_argument("log: undeclared field: "+name);
        const auto& kind = schema.at(name);
        if (kind.is_object()) { validate_values(kind,value); continue; }
        const auto type=scalar(kind);
        if (type=="number" && value.is_number() && std::isfinite(value.get<double>())) continue;
        if (type=="integer" && value.is_number_integer()) continue;
        if (type=="boolean" && value.is_boolean()) continue;
        const auto* str = value.get_ptr<const std::string*>();
        if (str && ((type=="token" && identifier(*str)) || (type=="text" && str->size()<=1024))) continue;
        throw std::invalid_argument("log: invalid field value: "+name);
    }
    for (const auto& [name,kind] : schema.items())
        if (!content.contains(name) && !(kind.is_string() && kind.get_ref<const std::string&>().ends_with('?'))) throw std::invalid_argument("log: missing field: "+name);
}
}

// 校验定义后按功能、名称与版本查重，增加新版本时保留旧描述。
// 步骤：核对结构及大小 → 比较相同身份 → 固定宿主副本。
std::uint64_t LogMessages::define(std::string type, const Json& definition) {
    if (!identifier(type) || !definition.is_object() || definition.size()!=5 || definition.dump().size()>8192 ||
        !definition.contains("event") || !definition.contains("version") || !definition.contains("level") ||
        !definition.contains("meaning") || !definition.contains("fields") || !definition.at("event").is_string() ||
        !identifier(definition.at("event").get<std::string>()) || !definition.at("version").is_number_integer() ||
        definition.at("version")<=0 || definition.at("version")>UINT32_MAX ||
        !definition.at("meaning").is_string() || definition.at("meaning").get_ref<const std::string&>().empty())
        throw std::invalid_argument("log: invalid definition");
    const auto& level = definition.at("level");
    if (level!="debug" && level!="info" && level!="warn" && level!="error") throw std::invalid_argument("log: invalid level");
    validate_fields(definition.at("fields"),0);
    auto spec = definition;
    spec["type"] = std::move(type);
    for (std::size_t index=0; index<definitions_.size(); ++index) {
        const auto& old = definitions_[index];
        if (old.at("type")==spec.at("type") && old.at("event")==spec.at("event") && old.at("version")==spec.at("version")) {
            if (old!=spec) throw std::invalid_argument("log: conflicting event definition");
            return index+1;
        }
    }
    if (definitions_.size()>=1024) throw std::length_error("log: definition capacity exhausted");
    definitions_.push_back(std::move(spec));
    return definitions_.size();
}

// 把版本、含义和所用字段随事件保存，任意独立日志段均可查阅。
Json LogMessages::message(std::uint64_t handle, const Json& content) const {
    if (!handle || handle>definitions_.size()) throw std::invalid_argument("log: unknown definition");
    const auto& spec = definitions_[handle-1];
    validate_values(spec.at("fields"),content);
    if (content.dump().size()>8192) throw std::length_error("log: content too large");
    return {{"type",spec.at("type")},{"event",spec.at("event")},{"eventVersion",spec.at("version")},
        {"level",spec.at("level")},{"definition",{{"meaning",spec.at("meaning")},{"fields",spec.at("fields")}}},{"content",content}};
}
}
