#include "management/host.hpp"
#include "management/protocol.hpp"
#include "trace_read.hpp"
#include "message_store.hpp"
#include <algorithm>
#include <dafeiyu/model_protocol.hpp>
#include <dafeiyu/digest.hpp>
#include <iostream>
#include <thread>

namespace {
using namespace dfy;
using Json=nlohmann::json;
namespace fs=std::filesystem;
// 验收失败时输出可定位的业务边界。
void check(bool ok,const char* reason) {if (!ok) throw std::runtime_error(reason);}
// 等待真实宿主线程提交回执，超过期限即报告固定场景失败。
template<class F> void until(F done) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    while (!done()) {
        if (std::chrono::steady_clock::now()>end) throw std::runtime_error("domain dialogue timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
// 通过桌面协议发起、断窗后在终端核权追问，再由第二个窗口补读同一原件。
// 步骤：实收模型工具并提案 → 分离窗口 → 通过终端查询和批准 → 核对投递和实际送模。
void verify(const fs::path& package,const fs::path& root) {
    auto db=std::make_shared<app::MessageStore>(root);
    std::vector<model::Request> seen;
    fs::path trace;
    management::Host host([&] {
        auto application=std::make_unique<app::Application>(model::Config{},root/"packages",root,
            model::Backend{[&](const auto&,const model::Request& request) {
                seen.push_back(request);
                check(std::ranges::any_of(request.tools,[](const auto& tool){return tool.name=="domain_work";}),"missing work tool");
                const auto call=[](std::string id,Json parameters) {
                    return model::Response{{model::Role::assistant,"",{{std::move(id),"domain_work",parameters.dump()}}},model::FinishReason::tool_calls};
                };
                if (seen.size()==1) return call("discover",{{"operation","domains"}});
                if (seen.size()==2) {
                    check(std::ranges::any_of(request.messages,[](const auto& m){return m.role==model::Role::tool &&
                        m.content.find("example.status")!=m.content.npos;}),"provider not disclosed");
                    return call("proposal",{{"operation","propose"},{"package","example.status"},{"goal","focus"}});
                }
                return model::Response{{model::Role::assistant,"请核对面板委托。"}};
            }},app::ApplicationRunConfig{.trace_directory=root/"trace"});
        application->plugins().install(package);
        check(application->plugins().load("example.status")==0,"load panel failed");
        trace=application->trace_file();
        return application;
    },{},nullptr,db,"domain-host");
    const auto window=host.open_client();
    until([&]{return host.dialogue(0,window).accepting;});
    Json send{{"version","1"},{"request","send"},{"type","dialogue.submit"},{"command","1"},
        {"submission","proposal"},{"text","帮我把面板设置为专注，完成后告诉我"}};
    auto reply=management::dispatch(&host,send,window).at("receipt");
    check(reply.contains("storedMessage"),"desktop did not accept owner text");
    const auto id=reply.at("storedMessage").get<std::string>(),ref=db->conversation()+"/work/"+id;
    host.close_client(window);
    until([&]{return db->find("main",ref+"/proposal").has_value();});
    const auto terminal=host.open_client();
    unsigned sequence=0;
    const auto line=[&](const std::string& text) {
        Json command{{"action","line"},{"id",++sequence},{"text",text}};
        Json response;
        until([&]{response=host.terminal().exchange(terminal,command); return !response.is_null();});
        check(response.value("err",std::string{}).empty() && !response.contains("error"),"terminal refused command");
        const auto input=db->find("terminal",terminal+"/"+std::to_string(sequence)).value();
        return db->find("main","work-command/"+std::to_string(input.id)).value().envelope.at("text").get<std::string>();
    };
    check(line("/work status "+ref).find("待批准")!=std::string::npos,"proposal changed before approval");
    line("/work approve "+ref);
    until([&]{return db->find("main",ref+"/completion").has_value();});
    check(line("/work status "+ref).find("已生效")!=std::string::npos,"missing actual effect");
    line("/work approve "+ref);
    line("/work revise "+ref+" idle");
    const auto revision=db->find("terminal",terminal+"/"+std::to_string(sequence)).value();
    const auto revised=db->conversation()+"/work/"+std::to_string(revision.id);
    check(line("/work status "+ref).find(revised)!=std::string::npos &&
        line("/work status "+revised).find("待批准")!=std::string::npos,"terminal revision lost the original");
    line("/work approve "+revised);
    until([&]{return db->find("main",revised+"/completion").has_value();});
    const auto other=host.open_client();
    management::dispatch(&host,{{"version","1"},{"request","subscribe"},{"type","messages.subscribe"}},other);
    const auto page=management::dispatch(&host,{{"version","1"},{"request","read"},{"type","messages.read"},
        {"conversation",db->conversation()},{"direction","history"},{"cursor","0"},{"through",std::to_string(db->watermark())},{"limit",64}},other);
    unsigned original_deliveries=0,revised_deliveries=0;
    for (const auto& entry:page.at("records")) {
        const auto key=entry.value("submission",std::string{});
        if (key!=ref+"/completion" && key!=revised+"/completion") continue;
        const bool initial=key==ref+"/completion";
        if (initial) ++original_deliveries; else ++revised_deliveries;
        check(entry.at("sender")=="host" && entry.at("replyTo")==(initial ? id : std::to_string(revision.id)) &&
            entry.at("receipt").at("state")=="delivered","wrong recipient or source");
    }
    check(original_deliveries==1 && revised_deliveries==1,"missing or duplicated completion");
    host.close();
    until([&]{return host.exited();});
    check(!host.failed() && seen.size()==3,"unexpected model calls");
    std::size_t count=0;
    app::read_trace(trace,[&](const Json& event) {
        if (event.at("kind")=="model.prepared") {
            const auto wire=model::encode_request_fields(seen.at(count++),event.at("thinking").get<bool>());
            check(event.at("wireSha256")==platform::sha256(wire),"prepared request differs");
        }
    });
    check(count==seen.size(),"missing trace");
}
}
// 在单次运行的全新项目内档案验收，成功后清理本次数据库和 Trace。
int wmain(int argc,wchar_t** argv) {
    try {
        if (argc!=3) return 2;
        const auto root=fs::path(argv[2])/std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        verify(argv[1],root); fs::remove_all(root);
        return 0;
    } catch (const std::exception& error) {std::cerr<<error.what();return 1;}
}
