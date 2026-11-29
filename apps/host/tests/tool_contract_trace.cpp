#include "run_log.hpp"
#include "trace_commands.hpp"
#include <dafeiyu/model_protocol.hpp>
#include <dafeiyu/session.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

namespace {
using namespace dfy;
using namespace agent;
using namespace model;
using Json = nlohmann::json;
// 以原始回合报告契约轨迹或实际执行的差异。
void check(bool condition, const char* detail) { if (!condition) throw std::runtime_error(detail); }

// 经正式只读入口取得每一次准备和结束标记，同时核查诊断没有输出正文。
std::vector<Json> sizes(const std::filesystem::path& path,RunId run) {
    std::ostringstream out;
    app::review_trace(path,run,out,app::TraceReview::request_sizes);
    const auto text=out.str();
    check(text.find("PRIVATE_")==text.npos && text.find("original contract")==text.npos,"size report exposed private text");
    std::istringstream lines(text);
    std::vector<Json> rows;
    for(std::string line;std::getline(lines,line);) rows.push_back(Json::parse(line));
    return rows;
}

// 在早期记录、缺项与错位来源中核对 UTF-8 长度。原字段类型不符时保留缺失状态。
// 步骤：写入两个回合与多种来源布局 → 只取指定回合 → 核对归属和已知字节下界。
void legacy_sizes(const std::filesystem::path& file) {
    std::ofstream output(file,std::ios::binary);
    std::size_t seq=0;
    const auto write=[&](Json row){row["schema"]=1; row["seq"]=++seq; output << row.dump() << '\n';};
    write({{"kind","trace.open"}});
    Json input{
        {"tools",Json::array({Json{{"name","scan"},{"description","天地"},{"parameters","{}"}},Json{{"name","x"}}})},
        {"messages",Json::array({Json{{"content","鱼"},{"reasoningContent","PRIVATE_REASON"},{"toolCalls","PRIVATE_ARGUMENTS"}},
            Json{{"role","tool"}},Json{{"content",""}}})}};
    Json step{{"kind","model.prepared"},{"session",8},{"run",2},{"step",1},{"input",input}};
    write(step);
    step["step"]=2;
    step["messageEvidence"]=Json::array({Json{{"source","human"}}});
    write(step);
    step["step"]=3;
    step["messageEvidence"]=Json::array({Json{{"source","human"}},Json::object(),Json{{"source","PRIVATE_SOURCE"}}});
    write(step);
    write({{"kind","model.prepared"},{"session",8},{"run",2},{"step",4},{"wireBytes","PRIVATE_INVALID_COUNT"}});
    write({{"kind","model.prepared"},{"session",8},{"run",9},{"step",99}});
    write({{"kind","run.exited"},{"session",8},{"run",2}});
    write({{"kind","run.exited"},{"session",8},{"run",3}});
    output.close();

    const auto rows=sizes(file,{8,2});
    check(rows.size()==5 && rows.back().at("prepared")==4 && rows.back().at("runExited")==true && rows.back().at("traceClosed")==false,
        "selected run or incomplete tail lost");
    const auto& tools=rows[0].at("tools");
    const auto& first=tools.at("definitions")[0];
    check(tools.at("count")==2 && tools.at("knownFieldBytes")==13 && tools.at("incompleteDefinitions")==1 &&
        first.at("name")=="scan" && first.at("descriptionBytes")==6 && first.at("definitionBytes")==12 &&
        tools.at("definitions")[1].at("definitionBytes").is_null(),"wrong UTF-8 tool component sizes");
    const auto& missing=rows[0].at("messages");
    check(missing.at("sourceEvidence")=="missing" && missing.at("bySource").at("unattributed").at("count")==3 &&
        missing.at("missingContent")==1 && missing.at("knownContentBytes")==3 && rows[0].at("wireBytes").is_null(),"missing old fields became zero");
    check(rows[1].at("messages").at("sourceEvidence")=="misaligned" && !rows[1].at("messages").at("bySource").contains("human"),
        "misaligned sources attributed by position");
    const auto& known=rows[2].at("messages").at("bySource");
    check(known.at("human").at("knownContentBytes")==3 && known.at("unattributed").at("missingContent")==1 &&
        known.at("unrecognized").at("missingContent")==0 && rows[3].at("tools").is_null() && rows[3].at("messages").is_null() &&
        rows[3].at("wireBytes").is_null(),
        "source absence or unrecognized source not retained");
    const auto no_model=sizes(file,{8,3});
    check(no_model.size()==1 && no_model[0].at("prepared")==0 && no_model[0].at("runExited")==true,"run without prepared model disappeared");
}

// 同会话连续改变展示次序、执行授权、契约版本和历史代次，始终走正式模型提交。
// 步骤：冻结原序与收窄授权 → 在提交前撤权 → 恢复并升级契约 → 核对每步的原定义位置。
void verify(const std::filesystem::path& root) {
    auto log = std::make_shared<app::RunLog>(root);
    auto events = std::make_shared<dfy::events::BroadcastChannel>(std::make_shared<dfy::events::EventStore>(16,64),1,8);
    ToolCatalog catalog;
    const std::string id = "fixture/read", other = "fixture/alternate";
    const std::string schema = R"({"type":"object","properties":{},"additionalProperties":false})";
    unsigned invoked = 0;
    const auto factory = [&](const ToolInvocation&) {
        ++invoked;
        return completed_tool({true,ToolEffect::not_applied,"read",ToolError::none});
    };
    const auto owner = runtime::next_domain();
    auto handle = catalog.add({id,owner,1,{"read","original contract",schema}},factory);
    catalog.add({other,owner,1,{"alternate","alternate contract",schema}},factory);
    Session session({},events,Backend{[](const Config&,const Request& input) {
        if (input.messages.back().content=="revoke after preparation")
            return Response{{Role::assistant,"",{{"pending","read","{}"}}},FinishReason::tool_calls};
        return Response{{Role::assistant,"received"}};
    }},12,log->sinks("fixture"));
    const std::vector<std::string> both{id,other}, reversed{other,id};
    // 将每个测试输入绑定到当步授权，等待工作与回合均实际退出。
    const auto run = [&](const std::vector<std::string>& grant, const std::string& prompt, bool clear=false) {
        RunOptions options;
        options.tools = catalog.snapshot(grant);
        options.replace_history = clear;
        bool revoked = false;
        options.text_hook = [&](TextHookPoint point,const auto&,auto field,auto,auto) -> std::optional<std::string> {
            if (prompt=="revoke after preparation" && !revoked && point==TextHookPoint::model_request && field=="system") {
                catalog.enable(handle,false);
                revoked = true;
            }
            return {};
        };
        const auto turn = session.begin(prompt,std::move(options));
        const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(4);
        while (session.busy() && std::chrono::steady_clock::now()<end) { session.advance(); std::this_thread::yield(); }
        check(!session.busy() && turn->answer()=="received","turn failed before recording its actual input");
    };
    run(both,"introduce");
    run(reversed,"repeat");
    run(both,"revoke after preparation");
    check(!invoked,"previous contract authorized a revoked tool");
    catalog.enable(handle,true);
    run(reversed,"back in scope");
    catalog.remove(handle);
    handle = catalog.add({id,owner,2,{"read","revised contract",schema}},factory);
    run(both,"updated");
    run(both,"new history",true);

    std::vector<Json> rows;
    std::ifstream stream(log->path());
    for (std::string line; std::getline(stream,line);) {
        auto row = Json::parse(line);
        if (row.at("kind")=="model.prepared") rows.push_back(std::move(row));
    }
    check(rows.size()==7,"unexpected decision count");
    const auto measured=sizes(log->path(),{session.id(),1});
    const auto& tools=measured.front().at("tools").at("definitions");
    check(measured.size()==2 && measured.front().at("wireBytes")==rows[0].at("wireBytes") && tools.size()==2 &&
        tools.at(0).at("name")=="alternate" && tools.at(0).at("descriptionBytes")==std::string_view("alternate contract").size() &&
        tools.at(0).at("parametersBytes")==schema.size() && measured.front().at("messages").at("count")==rows[0].at("input").at("messages").size(),
        "actual prepared request or largest tool not reflected in size report");
    legacy_sizes(log->path().parent_path()/"older-sizes.jsonl");
    const auto at = [&](std::size_t n) -> const Json& { return rows.at(n).at("toolContracts"); };
    const auto change = [&](std::size_t n, std::string state) {
        return at(n).at("changes")==Json::array({Json{{"id",id},{"state",std::move(state)}}});
    };
    check(at(0).at("changes").size()==2 && at(0).at("available").at(0).at("id")==other &&
        at(1).at("changes").empty() && at(1).at("available")==at(0).at("available") &&
        at(2).at("changes").empty() && change(3,"left") && change(4,"entered") && change(5,"updated"),
        "introduced, reordered, temporarily unavailable or revised contract was misattributed");
    const auto& origin = at(4).at("available").at(1).at("origin");
    const auto& updated = at(5).at("available").at(1);
    check(origin.at("run")==1 && origin.at("step")==1 && origin.at("attempt")==1 &&
        rows[0].at("input").at("tools").at(origin.at("toolIndex").get<std::size_t>()).at("description")=="original contract" &&
        updated.at("contract")==2 && updated.at("origin").at("run")==5 && at(6).at("baseline")=="history" &&
        at(6).at("epoch")!=at(5).at("epoch") && at(6).at("available").at(1).at("origin").at("run")==6,
        "contract reference did not resolve to its own version and history");
}

// 对比同一实发请求的等价参数、不同顺序与空工具，核对思考字段的实际编码差异。
// 步骤：写入四次准备记录 → 用供应商编码对照尺寸 → 核对工具顺序和消息公共前缀。
void projection_variants(const std::filesystem::path& root) {
    auto log=std::make_shared<app::RunLog>(root);
    auto sink=log->sinks("projection",true);
    model::Request actual{{{Role::user,"first"},{Role::assistant,"answer"},{Role::user,"next"}},
        {{"first","first tool",R"({"type":"object"})"},{"second","second tool","{}"}}};
    actual.messages[1].reasoning_content="retained only while tools are available";
    auto equivalent=actual.tools, reordered=actual.tools;
    equivalent.front().parameters=R"({ "type" : "object" })";
    std::reverse(reordered.begin(),reordered.end());
    const std::vector<ToolDefinition> empty;
    const std::array<const std::vector<ToolDefinition>*,4> variants{&actual.tools,&equivalent,&reordered,&empty};
    ModelCapture captured{ModelCapturePhase::prepared,{{{1,1},1},1},"fixed","fixed"};
    captured.input=&actual;
    captured.thinking=true;
    captured.purpose="fixture";
    for (const auto* tools:variants) {
        captured.projected_tools=tools;
        sink.model(captured);
    }
    std::ifstream file(log->path(),std::ios::binary);
    std::vector<Json> projections;
    for (std::string line; std::getline(file,line);) {
        const auto row=Json::parse(line);
        if (row.at("kind")=="model.prepared") projections.push_back(row.at("projection"));
    }
    check(projections.size()==variants.size(),"missing projection sample");
    const auto original_bytes=model::encode_request_fields(actual,true).size();
    for (std::size_t i=0;i<variants.size();++i) {
        auto projected=actual;
        projected.tools=*variants[i];
        check(projections[i].at("originalFieldBytes")==original_bytes &&
            projections[i].at("projectedFieldBytes")==model::encode_request_fields(projected,true).size(),
            "shadow field size differs from provider encoder");
    }
    check(!projections[0].contains("firstToolDifference") && !projections[1].contains("firstToolDifference") &&
        projections[0].at("toolsSha256")==projections[1].at("toolsSha256") && projections[1].at("commonMessages")==3 &&
        projections[2].at("firstToolDifference")==0 && projections[2].at("commonMessages")==3 &&
        projections[3].at("firstToolDifference")==0 && projections[3].at("commonMessages")==1 &&
        projections[3].at("firstChangedRole")=="assistant","tool comparison lost ordering or thinking-dependent messages");
}

// 验证小模型窗口压缩普通问答后，下一步的有效定义仍可沿原发现位置取得完整参数。
// 步骤：在同一授权下积累长答复 → 确认供应商投影已经归档 → 回读首次定义并对照当步工具。
void compressed_contract(const std::filesystem::path& root) {
    auto log = std::make_shared<app::RunLog>(root);
    auto events = std::make_shared<dfy::events::BroadcastChannel>(std::make_shared<dfy::events::EventStore>(16,64),1,8);
    ToolCatalog catalog;
    const std::string id = "fixture/stock";
    const std::string schema = R"({"type":"object","properties":{"place":{"type":"string"}},"required":["place"],"additionalProperties":false})";
    catalog.add({id,runtime::next_domain(),3,{"stock","read current stock",schema}},[](const ToolInvocation&) {
        return completed_tool({true,ToolEffect::not_applied,"stock",ToolError::none});
    });
    Config config;
    config.context_window_tokens = 14*1024;
    config.reserved_output_tokens = 512;
    const std::string answer(1700,'a');
    Session session(config,events,Backend{[&](const Config&,const Request&) { return Response{{Role::assistant,answer}}; }},4,log->sinks("long"));
    RunOptions options;
    options.tools = catalog.snapshot(std::span(&id,1));
    for (unsigned i=0; i<15; ++i) {
        const auto turn = session.begin("count "+std::to_string(i),options);
        const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(4);
        while (session.busy() && std::chrono::steady_clock::now()<end) { session.advance(); std::this_thread::yield(); }
        check(!session.busy() && turn->answer()==answer,"small window interrupted completed dialogue");
    }
    std::ifstream stream(log->path());
    Json first;
    bool archived = false;
    for (std::string line; std::getline(stream,line);) {
        const auto row = Json::parse(line);
        if (row.at("kind")!="model.prepared") continue;
        if (first.is_null()) { first = row; continue; }
        for (const auto& source : row.at("messageEvidence")) if (source.at("source")=="host_summary") archived = true;
        const auto& refs = row.at("toolContracts");
        const auto& current = refs.at("available").front();
        const auto& origin = current.at("origin");
        check(refs.at("changes").empty() && current.at("contract")==3 && origin.at("run")==first.at("run") &&
            origin.at("step")==first.at("step") && origin.at("attempt")==first.at("attempt") &&
            row.at("input").at("tools").front()==first.at("input").at("tools").at(origin.at("toolIndex").get<std::size_t>()),
            "history compression lost the first effective tool definition");
    }
    check(archived,"fixture did not reach history compression");
}
}
// 使用本地固定响应和隔离的轨迹目录验收工具契约。
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc!=2) return 2;
        verify(argv[1]);
        compressed_contract(argv[1]);
        projection_variants(argv[1]);
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
