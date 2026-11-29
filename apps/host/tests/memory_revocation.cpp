#include "../../../tests/decision_input.hpp"
#include "application.hpp"
#include "main_messages.hpp"
#include "management/host.hpp"
#include "management/message_protocol.hpp"
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <algorithm>
#include <atomic>
#include <iostream>
#include <mutex>
#include <thread>

namespace {
using namespace dfy;
using Json = nlohmann::json;
// 让失败信息直接指出消失的投递或授权事实。
void check(bool passed, const char* reason) { if (!passed) throw std::runtime_error(reason); }

struct Fixture {
    std::shared_ptr<app::MessageStore> store;
    std::filesystem::path database;
    std::mutex mutex;
    std::vector<std::uint64_t> sent;
    app::Application host;
    std::string instance;
    // 在真实业务线程与档案上绑定固定响应，记录实际送给模型的原消息号。
    Fixture(const std::filesystem::path& data, std::string name="fixture")
        : store(std::make_shared<app::MessageStore>(data)), database(data/"main-conversation.sqlite3"),
          host({},data/"empty",data,model::Backend{[this](const auto&,const model::Request& request) {
              std::lock_guard lock(mutex);
              sent.push_back(test::business_messages(request).back().source_message);
              return model::Response{{model::Role::assistant,"固定答复"}};
          }}), instance(std::move(name)) { host.bind_messages(store,instance,nullptr); }
    // 经受信档案管理入口核对已提交的权限修订。
    std::int64_t revision() { return host.main_messages()->profile_info().at("chatMemoryRevision").get<std::int64_t>(); }
    // 在独立只读 SQLite 连接上核对预先收录的原件仍有权限，避免读取事务内的暂态。
    bool authorized(const std::string& ref) const {
        sqlite3* db=nullptr;
        const auto path=database.u8string();
        const auto opened=sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()),&db,SQLITE_OPEN_READONLY,nullptr);
        std::unique_ptr<sqlite3,decltype(&sqlite3_close)> close(db,&sqlite3_close);
        check(opened==SQLITE_OK,"read-only storage probe failed");
        sqlite3_stmt* query=nullptr;
        check(sqlite3_prepare_v2(db,"SELECT active FROM personal_memory WHERE message=?",-1,&query,nullptr)==SQLITE_OK,"probe SQL");
        std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> finish(query,&sqlite3_finalize);
        check(sqlite3_bind_int64(query,1,std::stoll(ref.substr(ref.rfind('/')+1)))==SQLITE_OK && sqlite3_step(query)==SQLITE_ROW,"original missing");
        return sqlite3_column_int(query,0)!=0;
    }
    // 推进当前工作到指定条件，超时指出被卡住的回合或队首。
    template<class Ready> void until(Ready ready) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        do {
            host.advance();
            check(std::chrono::steady_clock::now()<deadline,"host did not reach expected state");
            std::this_thread::yield();
        } while (!ready());
    }
    // 等待主回合及全部可自动启动的队列项结算。
    void drain() { until([&]{return !host.conversation().busy() && host.conversation().display().queue.empty();}); }
    // 经终端新发真人原话，返回原回合身份。
    agent::RunId start(const std::string& key) {
        host.main_messages()->terminal(key,key);
        return host.conversation().display().turns.back().run;
    }
    // 创建获准原件并核验当前读取权。
    std::string grant(const std::string& key) {
        start(key); drain();
        const auto ref=store->conversation()+"/"+std::to_string(store->find("terminal",key)->id);
        host.main_messages()->change_memory(ref,"测试原件");
        check(authorized(ref),"fixture original not readable");
        return ref;
    }
    // 沿管理中心持久提交路径只交付新消息，同一提交读回原结果。
    Json submit(const std::string& key,const std::string& route,const std::string& text,agent::RunId run={},std::string owner={}) {
        const auto envelope=app::user_envelope(route,text,owner.empty() ? instance : owner,run);
        const auto saved=store->put("desktop",key,envelope,{{"state","pending"}});
        if (saved.created) host.main_messages()->deliver(saved.message.id,envelope,saved.message.utc_ms);
        return store->receipt(saved.message.id);
    }
    // 查询固定模型是否实际收到某份持久原件。
    bool saw(std::string_view key) {
        const auto id=static_cast<std::uint64_t>(store->find("desktop",key)->id);
        std::lock_guard lock(mutex);
        return std::ranges::find(sent,id)!=sent.end();
    }
};
// 按发令原件核对权限事务、当前读取投影和模型投递状态。
Json effect(Fixture& f,const std::string& key,const std::string& ref,bool changed,const char* state) {
    const auto receipt=f.store->find("desktop",key)->receipt;
    check(receipt.at("state")==state,"incorrect delivery state");
    const auto& value=receipt.at("memoryRevocation");
    check(value.at("reference")==ref && value.at("changed")==changed &&
        value.at("revision")==std::to_string(f.revision()) && !f.authorized(ref),"incorrect revocation effect");
    return receipt;
}
// 核对新发、追加接纳、取消、无效原件以及同提交和同文异号重试。
// 步骤：验证直接撤权 → 对照拒绝与真实接纳 → 核对容量、取消和关闭边界。
void direct(const std::filesystem::path& data) {
    Fixture f(data);
    const auto ref=f.grant("第一份"), command="撤回记忆 "+ref;
    const auto revision=f.revision();
    f.submit("直接","send",command); f.drain();
    const auto original=effect(f,"直接",ref,true,"accepted");
    check(f.saw("直接") && f.revision()==revision+1,"normal send skipped model or revision");
    check(f.submit("直接","send",command)==original,"same submission lost original effect");
    f.submit("再次","send",command); f.drain();
    effect(f,"再次",ref,false,"accepted");
    check(f.saw("再次") && f.revision()==revision+1,"duplicate revocation changed revision");
    const auto unchanged=f.start("幂等补充前驱");
    f.submit("幂等补充","append",command,unchanged); f.drain();
    effect(f,"幂等补充",ref,false,"submitted");
    check(f.saw("幂等补充"),"unchanged permission needlessly cancelled the run");
    const auto second=f.grant("第二份"), next="撤回记忆 "+second;
    const auto run=f.start("带有旧授权的主人私聊");
    check(f.submit("忙碌新发","send",next).at("state")=="rejected","busy send admitted");
    check(f.submit("旧实例","append",next,run,"old-instance").at("state")=="stale","old instance admitted");
    check(f.submit("错回合","append",next,{run.session,run.sequence+1}).at("state")=="stale","wrong run admitted");
    const auto invalid=f.submit("无效补充","append","撤回记忆 其他档案/3",run);
    check(invalid.at("reason")=="invalid_memory_reference" && !invalid.contains("memoryRevocation"),"invalid supplement not rejected");
    bool wrong_source=false;
    try { f.host.append_dialogue(run,next,{},static_cast<std::uint64_t>(f.store->find("terminal","第二份")->id)); }
    catch (const app::InvalidMemoryRevocation&) { wrong_source=true; }
    check(wrong_source && f.authorized(second) && f.revision()==revision+1,
        "refused input or wrong source changed permission");
    check(f.submit("追加","append",next,run).at("state")=="waiting","supplement not admitted");
    effect(f,"追加",second,true,"waiting"); f.drain();
    const auto cancelled=effect(f,"追加",second,true,"cancelled");
    check(cancelled.at("modelStep")=="0" && !f.saw("追加") && !f.saw("无效补充") && !f.saw("忙碌新发") &&
        f.revision()==revision+2,"cancelled supplement reached model or lost permission");
    check(f.submit("追加","append",next,run)==cancelled,"retried append lost original results");
    const auto third=f.grant("第三份"), pending="撤回记忆 "+third;
    const auto full=f.start("容量用例");
    for (unsigned i=0;i<agent::turn_input_count_limit;++i)
        check(f.host.append_dialogue(full,"普通补充").state==agent::InputAdmission::accepted,"fixture capacity");
    check(f.submit("超额","append",pending,full).at("state")=="full","capacity failed to reject");
    f.host.conversation().cancel();
    check(f.submit("已取消","append",pending,full).at("state")=="stale","cancelled turn admitted");
    f.drain();
    const auto malformed=f.submit("缺原件","send","撤回记忆");
    check(malformed.at("state")=="rejected" && malformed.at("reason")=="invalid_memory_reference" && !f.saw("缺原件"),
        "malformed command reached model");
    f.host.conversation().close();
    check(f.submit("已关新发","send",pending).at("state")=="rejected" &&
        f.submit("已关补充","append",pending,full).at("state")=="stale" && f.authorized(third) &&
        f.revision()==revision+2,"closed or full admission changed permission");
}
// 核对排队与撤权各自的生效时刻，恢复后错误队首允许后项正常启动。
// 步骤：排入并移除 → 取消后暂停 → 以新实例恢复 → 核对拒绝、权限与送模及再打开。
void queued(const std::filesystem::path& data) {
    std::string ref;
    std::int64_t revision=0;
    {
        Fixture f(data,"before");
        ref=f.grant("待撤原件"); revision=f.revision();
        const auto run=f.start("队列前驱");
        const auto removed=f.submit("移除","enqueue","撤回记忆 "+ref,run);
        check(f.host.remove_queued_dialogue(std::stoull(removed.at("nativeMessage").get<std::string>())),"remove queued item");
        check(f.submit("移除","enqueue","撤回记忆 "+ref,run).at("state")=="removed","removed retry resurrected queue");
        check(f.submit("无效队首","enqueue","撤回记忆 "+ref+"x",run).at("state")=="queued","invalid head failed to queue");
        check(f.submit("有效待发","enqueue","撤回记忆 "+ref,run).at("state")=="queued","valid command failed to queue");
        check(f.submit("后继普通消息","enqueue","继续回答",run).at("state")=="queued","following question failed to queue");
        f.host.conversation().cancel();
        f.until([&]{return !f.host.conversation().busy() && f.host.conversation().display().queue_paused;});
        check(f.authorized(ref) && f.revision()==revision,"removed, queued or paused input revoked");
    }
    {
        Fixture f(data,"after");
        const auto& display=f.host.conversation().display();
        check(display.queue_paused && display.queue.size()==3 && f.authorized(ref),"restore changed permission");
        check(!f.host.resume_dialogue_queue(display.queue.front().message+1),"wrong resume admitted");
        check(f.host.resume_dialogue_queue(display.queue.front().message),"restored queue cannot resume");
        f.drain();
        const auto invalid=f.store->find("desktop","无效队首")->receipt;
        check(invalid.at("state")=="rejected" && invalid.at("reason")=="invalid_memory_reference" &&
            !invalid.contains("memoryRevocation") && !f.saw("无效队首"),"invalid head delivered");
        effect(f,"有效待发",ref,true,"accepted");
        check(f.saw("有效待发") && f.saw("后继普通消息") && f.revision()==revision+1,"queue did not continue");
    }
    {
        Fixture f(data,"again");
        effect(f,"有效待发",ref,true,"accepted");
        check(f.host.conversation().display().queue.empty() && f.revision()==revision+1,"restored queue executed twice");
        const auto next=f.grant("新队列原件");
        const auto run=f.start("无需恢复的队首");
        f.submit("现场待发","enqueue","撤回记忆 "+next,run);
        check(f.authorized(next),"live queue applied permission before starting");
        f.drain(); effect(f,"现场待发",next,true,"accepted");
        check(f.saw("现场待发"),"live queued command skipped model");
    }
}
// 在补充已撤权、旧运行尚未发布最终投递回执时关闭宿主，再打开核对独立事实。
void interrupted(const std::filesystem::path& data) {
    std::string ref;
    {
        Fixture f(data);
        ref=f.grant("中断原件");
        const auto run=f.start("未结算旧回合");
        f.submit("已生效","append","撤回记忆 "+ref,run);
        effect(f,"已生效",ref,true,"waiting");
    }
    auto db=std::make_shared<app::MessageStore>(data);
    std::atomic_uint calls=0;
    management::Host resident([&] {
        return std::make_unique<app::Application>(model::Config{},data/"empty",data,model::Backend{[&](const auto&,const auto&) {
            ++calls; return model::Response{{model::Role::assistant,"固定答复"}};
        }});
    },{},nullptr,db,"restart");
    const auto client=resident.open_client();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    while (!resident.dialogue(0,client).display) {
        check(std::chrono::steady_clock::now()<deadline,"management host did not reopen");
        std::this_thread::yield();
    }
    management::message_request(resident,{{"type","messages.subscribe"},{"version","1"},{"request","first"}},client);
    const auto reply=management::message_request(resident,{{"type","messages.receipt"},{"version","1"},{"request","lookup"},
        {"conversation",db->conversation()},{"source","desktop"},{"submission","已生效"}},client);
    const auto& recovered=reply.at("record").at("receipt");
    check(calls==0 && recovered.at("state")=="unknown" && recovered.at("memoryRevocation").at("reference")==ref &&
        recovered.at("memoryRevocation").at("changed")==true && recovered.at("memoryRevocation").at("revision")=="2",
        "management receipt lost the actual effect or replayed the model");
}
}
// 在独立档案中验证真实三种来信路径和停止恢复的权限实效。
int wmain(int argc,wchar_t** argv) try {
    if (argc!=2) return 2;
    const auto data=std::filesystem::path(argv[1])/std::to_string(GetCurrentProcessId())/std::to_string(GetTickCount64());
    direct(data/"direct"); queued(data/"queued"); interrupted(data/"interrupted");
    return 0;
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
