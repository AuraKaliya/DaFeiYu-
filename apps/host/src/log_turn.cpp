#include "software_log_read.hpp"
#include "trace_commands.hpp"
#include "trace_read.hpp"
#include <map>
#include <optional>
#include <set>
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
using Json=nlohmann::json;
using Path=std::filesystem::path;
struct TurnSelection {
    std::string instance,work;
    Path trace;
    uint64_t session=0,turn=0,step=0,attempt=0,invocation=0;
};
// 读取正式标识，拒绝缺少作用域、空身份或重复过滤条件。
TurnSelection selection(std::span<const Path> args) {
    TurnSelection s;
    std::set<std::string> used;
    for (size_t i=0;i<args.size();i+=2) {
        const auto key=log_path_text(args[i]);
        if (i+1==args.size() || args[i+1].empty() || !used.insert(key).second) throw std::invalid_argument("log-turn: invalid options");
        const auto& value=args[i+1];
        if (key=="--trace") s.trace=value;
        else if (key=="--instance") s.instance=log_path_text(value);
        else if (key=="--work") s.work=log_path_text(value);
        else if (key=="--session") s.session=trace_id(value);
        else if (key=="--turn") s.turn=trace_id(value);
        else if (key=="--step") s.step=trace_id(value);
        else if (key=="--attempt") s.attempt=trace_id(value);
        else if (key=="--invocation") s.invocation=trace_id(value);
        else throw std::invalid_argument("log-turn: unknown option "+key);
    }
    if (s.instance.empty() || !s.session || !s.turn) throw std::invalid_argument("log-turn: instance, session and turn required");
    return s;
}
// 读取存在的无符号身份，缺号在关联中永远不能独立成立。
uint64_t number(const Json& row,const char* key) {
    const auto it=row.find(key);
    return it!=row.end() && it->is_number_unsigned() ? it->get<uint64_t>() : 0;
}
// 按完整记录输出文件行号，附有确定端点时保留单位与原时钟值。
void emit(std::ostream& out,const char* source,const Path& file,uint64_t line,const Json& row,Json timing=nullptr) {
    Json value{{"kind","record"},{"source",source},{"file",log_path_text(file)},{"line",line},{"record",row}};
    if (!timing.is_null()) value["timing"]=std::move(timing);
    out<<value.dump()<<'\n';
}
// 从相同单调时钟计算耗时，端点缺失或倒序时保留未知。
Json interval(const Json& start,const Json& end) {
    Json result{{"unit","ns"},{"start",start},{"end",end},{"duration",nullptr}};
    if (start.is_number_unsigned() && end.is_number_unsigned() && end>=start)
        result["duration"]=end.get<uint64_t>()-start.get<uint64_t>();
    return result;
}
struct Links {
    std::set<std::pair<uint64_t,std::string>> works;
    std::set<uint64_t> calls;
    std::set<std::pair<uint64_t,uint64_t>> steps;
    uint64_t owner=0,request=0;
};
// 只有相同插件代次的原工作、或该回合实际接纳的子请求，才能引入无顶层回合号的领域回执。
bool related(const Json& row,const TurnSelection& s,const Links& links) {
    const bool binding=row.at("kind")=="binding.work_settled";
    if (!binding && row.at("kind")!="mail.received") return false;
    if (!row.contains("body") || !row.at("body").is_object()) return false;
    const auto& body=row.at("body");
    const auto& action=body.contains("action") && body.at("action").is_object() ? body.at("action") : body;
    const auto owner=number(row,binding ? "owner" : "instance");
    if (!owner) return false;
    for (const auto key:{"work","bridgeWork"}) {
        const auto it=action.find(key);
        if (it!=action.end() && it->is_string() && links.works.contains({owner,it->get<std::string>()})) return true;
    }
    return s.work.empty() && !s.step && !s.attempt && !s.invocation && links.request &&
        links.owner==owner && number(action,"session")==s.session && number(action,"request")==links.request;
}
// 对同一回合单次读取 Trace；候选先于接纳时，按候选号等到原调用号已知再交付。
// 步骤：检查文件头实例 → 区分回合记录及领域回执 → 输出原行与计时 → 报告有效前缀。
void review(const TurnSelection& s,Links& links,Json& summary,std::ostream& out) {
    if (s.trace.empty()) { summary["traceStatus"]="notProvided"; return; }
    std::string status="readError";
    uint64_t count=0,nextLine=1;
    bool exited=false;
    std::map<uint64_t,Json> candidates,starts;
    const bool focused=s.invocation || !s.work.empty();
    const auto path=std::filesystem::absolute(s.trace);
    try {
        // 核对当前行的身份并输出已证关联；整行处理成功后才推进物理行号。
        const auto inspect=[&](const Json& row) {
            const auto& kind=row.at("kind");
            if (nextLine==1) {
                status="unlinked";
                if (row.contains("instance") && row.at("instance").is_string())
                    status=row.at("instance")==s.instance ? "linked" : "differentInstance";
                if (status!="linked") throw std::domain_error("trace instance not verified");
                return;
            }
            const auto output=[&](const Json& record,Json timing=nullptr) {
                emit(out,"trace",path,number(record,"seq"),record,std::move(timing)); ++count;
            };
            if (!matches_run(row,{s.session,s.turn})) {
                if (related(row,s,links)) output(row);
                return;
            }
            if (kind=="run.exited") exited=true;
            if (kind=="subagent.accepted") { links.owner=number(row,"instance"); links.request=number(row,"request"); }
            const auto step=number(row,"step"),attempt=number(row,"attempt");
            if ((s.step && s.step!=step) || (s.attempt && s.attempt!=attempt)) return;
            const auto invocation=number(row,"invocation"),candidate=number(row,"candidate");
            if (kind=="model.prepared") candidates.clear();
            if (focused && kind=="tool.candidate" && candidate) { candidates[candidate]=row; return; }
            if (focused && !(invocation && links.calls.contains(invocation)) &&
                !(kind.get_ref<const std::string&>().starts_with("model.") && links.steps.contains({step,attempt}))) return;
            if (const auto it=candidates.find(candidate); it!=candidates.end()) { output(it->second); candidates.erase(it); }
            Json timing;
            if (kind=="tool.admitted" && invocation && row.value("accepted",false)) starts[invocation]=row.value("timeNs",Json(nullptr));
            if (kind=="tool.exited" && invocation) {
                const auto it=starts.find(invocation);
                timing=interval(it==starts.end() ? Json(nullptr) : it->second,row.value("timeNs",Json(nullptr)));
            } else if (kind=="model.exited") {
                timing=interval(row.value("startedNs",Json(nullptr)),row.value("finishedNs",Json(nullptr)));
                timing["queue"]=interval(row.value("submittedNs",Json(nullptr)),row.value("startedNs",Json(nullptr)));
            }
            output(row,std::move(timing));
        };
        const auto closed=read_trace(s.trace,[&](const Json& row) {
            inspect(row);
            ++nextLine;
        });
        status=closed ? "closed" : "incomplete";
        summary["runExited"]=exited;
    } catch (const std::exception& error) {
        summary["ok"]=false;
        summary["traceError"]=error.what();
        if (status=="linked" || status=="readError") { status="readError"; summary["traceErrorLine"]=nextLine; }
    }
    summary["traceStatus"]=status;
    summary["traceMatched"]=count;
}
}
// 用软件记录定位原调用并在同一宿主的 Trace 核对原件，即使缺少对侧也报告已证范围。
int query_log_turn(std::span<const Path> args,std::ostream& out) {
    if (args.empty()) throw std::invalid_argument("log-turn: software logs required");
    const auto s=selection(args.subspan(1));
    Links links;
    if (s.invocation && s.work.empty()) links.calls.insert(s.invocation);
    uint64_t count=0;
    auto summary=scan_software_logs(args.front(),[&](const Path& file,uint64_t line,const Json& row) {
        if (!row.contains("instance") || row.at("instance")!=s.instance || number(row,"session")!=s.session ||
            number(row,"turn")!=s.turn || (s.step && number(row,"step")!=s.step) ||
            (s.attempt && number(row,"attempt")!=s.attempt) || (s.invocation && number(row,"invocation")!=s.invocation) ||
            (!s.work.empty() && (!row.contains("work") || row.at("work")!=s.work))) return;
        if (row.contains("work") && row.at("work").is_string() && number(row,"pluginInstance"))
            links.works.emplace(number(row,"pluginInstance"),row.at("work").get<std::string>());
        if (const auto call=number(row,"invocation")) links.calls.insert(call);
        links.steps.emplace(number(row,"step"),number(row,"attempt"));
        emit(out,"software",file,line,row); ++count;
    });
    summary["softwareMatched"]=count;
    summary["runExited"]=nullptr;
    review(s,links,summary,out);
    out<<summary.dump()<<'\n';
    return summary.at("ok").get<bool>() ? 0 : 1;
}
}
