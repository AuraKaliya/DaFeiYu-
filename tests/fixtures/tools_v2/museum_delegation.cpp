#include <dafeiyu/delegation_abi_v2.h>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {
using Json=nlohmann::json;
namespace fs=std::filesystem;
// 在有效的原生回调内读取此实例配置。
extern "C" const char* dfy_museum_settings(dfy_v2_instance*);
// 生成单次只读调用可用的字符串视图。
dfy_v2_string_view view(const std::string& s) {return {s.data(),s.size()};}
// 在借用范围内复制原号，拒绝空字段。
std::string text(dfy_v2_string_view s) {
    if (!s.data || !s.length || s.length>1024) throw std::invalid_argument("fixture: invalid input");
    return {s.data,static_cast<std::size_t>(s.length)};
}
// 以 UTF-8 解释隔离测试指定的馆藏账本路径。
fs::path ledger_path(const Json& cfg) {
    const auto& bytes=cfg.at("ledger").get_ref<const std::string&>();
    return fs::path(std::u8string(bytes.begin(),bytes.end()));
}
// 从场景独立的馆藏台账读取原工作证据，原号作为 JSON 键。
Json ledger(const fs::path& path) {
    if (!fs::exists(path)) return Json{{"starts",0},{"records",Json::object()}};
    std::ifstream input(path,std::ios::binary);
    return Json::parse(input);
}
// 只有已配置馆藏台账的实例提供借出服务。
dfy_v2_status DFY_V2_CALL describe(dfy_v2_instance* raw,dfy_v2_delegation_description* out,dfy_v2_error*) {
    try {
        const auto cfg=Json::parse(dfy_museum_settings(raw));
        if (!out || out->struct_size!=sizeof(*out)) return DFY_V2_INVALID_ARGUMENT;
        static thread_local std::string desk;
        desk=cfg.at("desk").get<std::string>();
        static constexpr char description[]="Check out the requested catalogue entry.";
        out->reserved=0; out->binding=view(desk); out->description={description,sizeof(description)-1};
        return DFY_V2_OK;
    } catch (...) {return DFY_V2_UNSUPPORTED;}
}
// 先将借出事实写到独立账本并关闭文件，再按故障开关结束进程。
// 步骤：核对对象及原号 → 登记实际调用次数和借出 → 在接纳回到宿主前中断。
dfy_v2_status DFY_V2_CALL checkout(dfy_v2_instance* raw,dfy_v2_string_view ref,dfy_v2_string_view binding,
    dfy_v2_string_view goal,dfy_v2_error*) {
    try {
        const auto cfg=Json::parse(dfy_museum_settings(raw));
        if (text(binding)!=cfg.at("desk").get_ref<const std::string&>()) return DFY_V2_INVALID_ARGUMENT;
        const auto path=ledger_path(cfg);
        auto book=ledger(path);
        const auto id=text(ref),entry=text(goal);
        auto& records=book.at("records");
        if (records.contains(id) && records.at(id)!=entry) return DFY_V2_INVALID_ARGUMENT;
        records[id]=entry; book["starts"]=book.at("starts").get<int>()+1;
        std::ofstream out(path,std::ios::binary|std::ios::trunc); out<<book.dump(); out.close();
        if (!out) return DFY_V2_FAILED;
        if (cfg.value("crash",false)) std::_Exit(37);
        return DFY_V2_OK;
    } catch (...) {return DFY_V2_FAILED;}
}
// 从原工作号读取借出事实，归还柜台的独立结算标志决定实际退出。
dfy_v2_status DFY_V2_CALL read(dfy_v2_instance* raw,dfy_v2_string_view ref,dfy_v2_string_view binding,
    dfy_v2_delegation_receipt* out,dfy_v2_error*) {
    try {
        const auto cfg=Json::parse(dfy_museum_settings(raw));
        if (!out || out->struct_size!=sizeof(*out) || text(binding)!=cfg.at("desk").get_ref<const std::string&>()) return DFY_V2_INVALID_ARGUMENT;
        const auto path=ledger_path(cfg);
        const auto records=ledger(path).at("records");
        if (!records.contains(text(ref))) return DFY_V2_NOT_FOUND;
        static thread_local std::string detail;
        const bool verified=records.at(text(ref))!="B-9" || fs::exists(path.parent_path()/"verified");
        detail=verified ? "借出馆藏 "+records.at(text(ref)).get<std::string>() : "柜台已结算，借出凭据待核";
        out->accepted=1; out->effect=verified ? DFY_V2_TOOL_APPLIED : DFY_V2_TOOL_UNKNOWN;
        out->exited=fs::exists(path.parent_path()/"settled"); out->detail=view(detail);
        return DFY_V2_OK;
    } catch (...) {return DFY_V2_FAILED;}
}
// 接收撤销后保留已经写实的借出，结算仍由独立柜台完成。
dfy_v2_status DFY_V2_CALL cancel(dfy_v2_instance* raw,dfy_v2_string_view ref,dfy_v2_string_view binding,dfy_v2_error* error) {
    dfy_v2_delegation_receipt result{sizeof(result)};
    return read(raw,ref,binding,&result,error);
}
const dfy_v2_delegation_api api={{sizeof(dfy_v2_delegation_api),1},describe,checkout,read,cancel};
}
// 交给测试 DLL 查询入口的常量 ABI 表。
extern "C" const dfy_v2_delegation_api* dfy_museum_delegation() {return &api;}
