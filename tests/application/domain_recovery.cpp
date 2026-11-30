#include "main_messages.hpp"
#include "application.hpp"
#include <fstream>
#include <iostream>
#include <thread>

namespace {
using namespace dfy;
using Json=nlohmann::json;
namespace fs=std::filesystem;
const std::string library="fixture.circulation";
// 失败时向驱动报告具体检查点。
void check(bool valid,const char* why) {if (!valid) throw std::runtime_error(why);}
// 读取独立馆藏账本，直接核对真实派发次数与原对象。
Json book(const fs::path& root) {std::ifstream file(root/"ledger.json",std::ios::binary);return Json::parse(file);}
// 指定不同柜台或注入崩溃，只写本例隔离档案。
void settings(const fs::path& root,std::string desk,bool crash) {
    const auto path=root/"plugins"/library;
    fs::create_directories(path);
    const auto utf8=(root/"ledger.json").u8string();
    std::ofstream(path/"settings.json",std::ios::binary)<<Json{{"desk",desk},{"crash",crash},
        {"ledger",std::string(utf8.begin(),utf8.end())}}.dump();
}
// 验证领域先完成实效后退出进程，恢复期间只能按原号取证。
// 步骤：真实领域提案并在提交后崩溃 → 缺席、换绑和原绑定对照 → 改口与迟到结果分属各自委托。
void verify(const fs::path& dll,const fs::path& root,const std::string& phase) {
    const bool crash=phase=="crash", reopen=phase=="reopen";
    auto db=std::make_shared<app::MessageStore>(root);
    std::size_t calls=0;
    app::Application host({},root/"packages",root,model::Backend{[&](const auto&,const model::Request& request) {
        ++calls;
        const auto call=[&](Json args) {
            return model::Response{{model::Role::assistant,"",{{std::to_string(calls),"domain_work",args.dump()}}},model::FinishReason::tool_calls};
        };
        if (calls==1) return call({{"operation","domains"}});
        if (calls==2) {
            bool offered=false;
            for (const auto& message:request.messages)
                if (message.role==model::Role::tool && message.content.find(library)!=message.content.npos) offered=true;
            check(offered,"second domain was not discovered");
            return call({{"operation","propose"},{"package",library},{"goal","A-12"}});
        }
        return model::Response{{model::Role::assistant,"借出提案已登记。"}};
    }});
    host.bind_messages(db,phase,nullptr);
    auto& channel=*host.main_messages();
    app::DelegationStore records(*db);
    const auto reference=[&](const std::string& submission) {
        return db->conversation()+"/work/"+std::to_string(db->find("terminal",submission).value().id);
    };
    if (crash) {
        const auto package=root/"packages"/library;
        fs::create_directories(package);
        fs::copy_file(dll,package/dll.filename());
        std::ofstream(package/"plugin.json")<<Json{{"manifest_version",1},{"id",library},{"name","馆藏借出"},
            {"version","1.0.0"},{"abi_version",2},{"entry",dll.filename().string()}}.dump();
        settings(root,"desk-A",true);
        host.plugins().refresh();
        check(host.plugins().load(library)==0,"failed to load original domain");
        channel.terminal("stale","/work propose "+library+" V-8");
        channel.terminal("loan","请借出 A-12，收到回执后告诉我");
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while (host.conversation().busy()) {host.advance(); check(std::chrono::steady_clock::now()<deadline,"proposal stalled");}
        check(calls==3 && records.read(reference("loan")).phase=="proposed","proposal missing");
        channel.terminal("accept","/work approve "+reference("loan"));
        throw std::runtime_error("fixture did not interrupt the host");
    }
    const auto original=reference("loan");
    if (reopen) {
        check(records.read(original).phase=="finished" && !records.read(original).following &&
            !records.next(0) && db->find("main",reference("revise")+"/completion"),"lost settlement on restart");
        check(book(root).at("starts")==2 && calls==0,"replayed external effect");
        return;
    }
    check(book(root).at("starts")==1 && book(root).at("records").at(original)=="A-12","external effect missing");
    channel.terminal("absent","/work status "+original);
    check(records.read(original).phase=="checking" && records.read(original).effect=="unknown","absent plugin fabricated effect");
    settings(root,"desk-B",false);
    check(host.plugins().load(library)==0,"failed to load replacement");
    channel.terminal("mismatch","/work status "+original);
    check(records.read(original).effect=="unknown","wrong desk certified effect");
    check(host.plugins().unload(library)==plugins::ShutdownResult::closed,"replacement still busy");
    settings(root,"desk-A",false);
    check(host.plugins().load(library)==0,"failed to reload original desk");
    channel.terminal("query","/work status "+original);
    check(records.read(original).phase=="accepted" && records.read(original).effect=="applied","original receipt not recovered");
    bool stale=false;
    try {channel.terminal("old-grant","/work approve "+reference("stale"));} catch (const std::runtime_error&) {stale=true;}
    check(stale && book(root).at("starts")==1,"old grant started new effect");
    channel.terminal("withdraw-me","/work propose "+library+" C-4");
    const auto withdrawn=reference("withdraw-me");
    channel.terminal("withdraw","/work cancel "+withdrawn);
    channel.terminal("withdrawn-approve","/work approve "+withdrawn);
    check(!records.read(withdrawn).following && records.read(withdrawn).phase=="proposed" && book(root).at("starts")==1,
        "withdrawing a pending proposal did not invalidate its grant");
    channel.terminal("again","/work approve "+original);
    channel.terminal("revise","/work revise "+original+" B-9");
    const auto revised=reference("revise");
    bool forked=false;
    try {channel.terminal("stale-revision","/work revise "+original+" C-5");} catch (const std::runtime_error&) {forked=true;}
    check(forked && records.read(original).replacement==revised && records.read(revised).previous==original,
        "revision forked or lost its original work");
    std::ofstream(root/"settled")<<"yes";
    channel.terminal("late","/work status "+original);
    check(!records.read(original).following && records.read(original).phase=="finished" &&
        records.read(revised).phase=="proposed" && !db->find("main",original+"/completion"),"late result reached new goal");
    channel.terminal("revoked","/work approve "+original);
    check(book(root).at("starts")==1,"withdrawn authority dispatched");
    channel.terminal("new-grant","/work approve "+revised);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(4);
    while (!db->find("main",revised+"/completion")) {
        host.advance(); check(std::chrono::steady_clock::now()<deadline,"new goal notification missing");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto notice=db->find("main",revised+"/completion").value();
    check(records.read(revised).phase=="finished" && records.read(revised).effect=="unknown","exit fabricated an effect");
    std::ofstream(root/"verified")<<"yes";
    channel.terminal("late-proof","/work status "+revised);
    check(records.read(revised).effect=="applied" && db->find("main",revised+"/completion")->id==notice.id,
        "late effect was lost or duplicated the original notice");
    check(notice.envelope.at("replyTo")==std::to_string(records.read(revised).message) &&
        notice.envelope.at("text").get<std::string>().find("B-9")!=std::string::npos &&
        !db->find("main",original+"/completion") && book(root).at("starts")==2 && calls==0,"wrong notification");
}
}
// 进程边界由 CTest 驱动控制，模型始终使用本地固定响应。
int wmain(int argc,wchar_t** argv) {
    try {if (argc!=4) return 2;verify(argv[1],argv[2],std::filesystem::path(argv[3]).string());return 0;}
    catch (const std::exception& e) {std::cerr<<e.what();return 1;}
}
