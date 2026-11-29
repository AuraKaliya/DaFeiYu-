#include "software_log_read.hpp"
#include <charconv>
#include <chrono>
#include <map>
#include <set>
#include <optional>
#include <sstream>
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
using Json=nlohmann::json;
struct Selection {
    std::map<std::string,std::string> equal,fields;
    std::optional<int64_t> from,to;
};
// 解析带时区的 ISO 时刻，使用半开区间所需的 UTC 毫秒。
int64_t instant(const std::string& value) {
    using namespace std::chrono;
    const auto bad=[] { throw std::invalid_argument("log: expected ISO time with timezone"); };
    if (value.size()<20) bad();
    auto date=value.substr(0,value.size()-1);
    int offset=0;
    if (value.back()!='Z') {
        const auto split=value.size()-6;
        if ((value[split]!='+' && value[split]!='-') || value[split+3]!=':') bad();
        const auto part=[&](size_t at) {
            const char a=value[at],b=value[at+1];
            if (a<'0' || a>'9' || b<'0' || b>'9') bad();
            return (a-'0')*10+b-'0';
        };
        const auto hours=part(split+1),minutes=part(split+4);
        if (hours>23 || minutes>59) bad();
        offset=(hours*60+minutes)*(value[split]=='+' ? 1 : -1);
        date=value.substr(0,split);
    }
    std::istringstream input(date);
    sys_time<milliseconds> point;
    if (!(input>>parse("%FT%T",point)) || input.peek()!=EOF) bad();
    return (point.time_since_epoch()-minutes(offset)).count();
}
// 将 CLI 参数转换为确定性的相等过滤和发生时间窗，拒绝歧义或未知选项。
Selection options(std::span<const std::filesystem::path> args) {
    Selection result;
    const std::set<std::string> common{"type","event","level","instance","component","session","turn","step","attempt","invocation","work","pluginInstance"};
    std::set<std::string> unique;
    for (size_t i=0;i<args.size();i+=2) {
        const auto opt=log_path_text(args[i]);
        if (!opt.starts_with("--") || i+1==args.size()) throw std::invalid_argument("log: expected option and value");
        const auto name=opt.substr(2), value=log_path_text(args[i+1]);
        if (name!="field" && !unique.insert(name).second) throw std::invalid_argument("log: duplicate option");
        if (name=="from") result.from=instant(value);
        else if (name=="to") result.to=instant(value);
        else if (name=="field") {
            const auto sep=value.find('=');
            if (!value.starts_with("content.") || sep==value.npos || sep<=8) throw std::invalid_argument("log: expected content.field=value");
            const auto key=value.substr(8,sep-8);
            if (key.starts_with('.') || key.ends_with('.') || key.find("..")!=key.npos || !result.fields.emplace(key,value.substr(sep+1)).second)
                throw std::invalid_argument("log: invalid content field");
        } else if (common.contains(name)) result.equal.emplace(name,value);
        else throw std::invalid_argument("log: unknown option "+opt);
    }
    if (result.from && result.to && *result.from>*result.to) throw std::invalid_argument("log: reversed interval");
    return result;
}
// 按点号逐级查找结构化字段，保留缺失与空值的区别。
const Json* field(const Json& row,std::string_view path) {
    auto* current=&row;
    while (true) {
        if (!current->is_object()) return nullptr;
        const auto pos=path.find('.');
        const auto it=current->find(std::string(path.substr(0,pos)));
        if (it==current->end()) return nullptr;
        current=&*it;
        if (pos==path.npos) return current;
        path.remove_prefix(pos+1);
    }
}
// 只比较标量文本或原始数值，不把嵌套正文拼成可误匹配的显示字符串。
bool same(const Json* value,const std::string& expected) {
    if (!value || !value->is_primitive()) return false;
    return value->is_string() ? *value==expected : value->dump()==expected;
}
// 按公共身份和实际登记的字段筛选，旧格式软件事件有稳定的默认类型。
bool matches(const Json& row,const Selection& select) {
    for (const auto& [key,value]:select.equal) {
        if (key=="type" && !row.contains("type") && row.at("schema")==1 && value=="software") continue;
        if (!same(field(row,key),value)) return false;
    }
    for (const auto& [key,value]:select.fields)
        if (!field(row,"definition.fields."+key) || !same(field(row,"content."+key),value)) return false;
    if (!select.from && !select.to) return true;
    const auto time=field(row,"utcMs");
    return time && time->is_number_integer() && (!select.from || *time>=*select.from) && (!select.to || *time<*select.to);
}
}
// 逐条返回匹配位置和原件，最后交付扫描范围，即使零命中也可核对缺口。
int query_software_log(std::span<const std::filesystem::path> args,std::ostream& out) {
    if (args.empty()) throw std::invalid_argument("log: file or directory required");
    const auto select=options(args.subspan(1));
    uint64_t count=0;
    auto summary=scan_software_logs(args.front(),[&](const auto& path,uint64_t line,const Json& row) {
        if (!matches(row,select)) return;
        out<<Json{{"kind","record"},{"file",log_path_text(path)},{"line",line},{"record",row}}.dump()<<'\n';
        ++count;
    });
    summary["matched"]=count;
    out<<summary.dump()<<'\n';
    return summary.at("ok").get<bool>() ? 0 : 1;
}
}
