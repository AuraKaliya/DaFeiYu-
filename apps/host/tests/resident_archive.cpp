#include "message_store.hpp"
#include "management/client.hpp"
#include "management/local_pipe.hpp"
#include "resident_process.hpp"
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <string_view>
#include <semaphore>
#include <thread>

namespace {
using namespace std::chrono_literals;
using namespace dfy;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
// 毫秒计时从该次用户提交到首次取回结果。
long long ms(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();
}
// 检查协议回执以及隔离试验的前置条件。
void check(bool value,const char* reason) { if (!value) throw std::runtime_error(reason); }
// 同步采集一次正常的桌面异步提交，保留原始窗口自己的派发器。
struct Window {
    management::Client client;
    // 只连接已由验收程序创建的那份本体。
    Window(const fs::path& data, const std::string& definition) : client(data,definition,[]{}) {}
    // 用独立的回调对象接收回包，窗口退出保护由 Client 自身负责。
    std::future<Json> post(Json body) {
        body.update(Json{{"version","1"},{"request","measure"}});
        auto result=std::make_shared<std::promise<Json>>();
        auto future=result->get_future();
        check(client.post(body,[result](const auto& reply) { result->set_value(reply); }),"native client rejected request");
        return future;
    }
    // 推进该窗口的正常回调，记录等待期限并核实事件种类。
    Json receive(std::future<Json>& result, std::string_view event={}) {
        const auto start=Clock::now();
        for (;;) {
            client.advance();
            if (result.wait_for(0ms)==std::future_status::ready) break;
            check(ms(start)<6000,"client timed out");
            std::this_thread::sleep_for(1ms);
        }
        auto reply=result.get();
        const auto& received=reply.at("event").get_ref<const std::string&>();
        if (!event.empty() && received!=event) throw std::runtime_error("unexpected native reply: "+received);
        return reply;
    }
    // 交付并等候一条窗口请求。
    Json ask(Json body,std::string_view event) { auto result=post(std::move(body)); return receive(result,event); }
};
// 建立正式管理中心的定界导出分页。
Json page(const Json& sub) {
    return {{"type","messages.read"},{"conversation",sub.at("conversation")},{"direction","history"},
        {"cursor","0"},{"through",sub.at("watermark")},{"limit",64}};
}
// 只对隔离资料库施加可恢复的 SQLite 事务锁。
struct ArchiveLock {
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db{nullptr,sqlite3_close};
    // 对已存在的数据库打开独立连接并接管连接寿命。
    explicit ArchiveLock(const fs::path& data) {
        const auto path=(data/"main-conversation.sqlite3").u8string();
        sqlite3* raw=nullptr;
        const auto status=sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()),&raw,SQLITE_OPEN_READWRITE,nullptr);
        db.reset(raw);
        check(status==SQLITE_OK,"open isolated database");
    }
    // 限于测试自己的占锁与归还两条语句。
    void sql(const char* statement) { check(sqlite3_exec(db.get(),statement,nullptr,nullptr,nullptr)==SQLITE_OK,"control transaction"); }
};
// 由正式可执行文件、两个桌面原生连接和独立数据锁测量端到端等待。
// 步骤：握手和空载基线 → 独占档案但单读房间 → 慢历史页和另一窗口房间快照 → 核对管道等待阶段。
void formal(const fs::path& profile,const fs::path& config,const fs::path& packages,unsigned pid) {
    const auto definition=management::startup_identity(config,packages,{});
    Window history(profile,definition), other(profile,definition);
    const Json room{{"type","room.read"}};
    const auto sub=history.ask({{"type","messages.subscribe"}},"messages.subscribed");
    // 旧客户只使用最初的端点，仍能建立订阅并在同一端点核对原水位。
    const auto legacy=management::resident_request(profile,{{"op","connect"},{"definition",definition}});
    const auto old_client=legacy.at("client");
    const auto request_on = [&](Json body,management::PipeLane lane=management::PipeLane::ordered) {
        body.update(Json{{"version","1"},{"request","legacy-read"}});
        return management::resident_request(profile,{{"op","request"},{"client",old_client},{"body",std::move(body)}},lane);
    };
    (void)request_on({{"type","messages.subscribe"}});
    check(request_on(page(sub)).at("records").size()==64,"legacy archive endpoint stopped serving pages");
    bool refused=false;
    try { (void)request_on(page(sub),management::PipeLane::published); }
    catch (const std::runtime_error&) { refused=true; }
    check(refused,"published endpoint accepted a dependent archive request");
    (void)management::resident_request(profile,{{"op","disconnect"},{"client",old_client}});
    // 同窗先投订阅、再立即投固定水位读页，分页必须等原订阅落定。
    Window joining(profile,definition);
    auto join=joining.post({{"type","messages.subscribe"}});
    auto joined_page=joining.post(page(sub));
    (void)joining.receive(join,"messages.subscribed");
    check(joining.receive(joined_page,"messages.page").at("records").size()==64,"page overtook its subscription");
    (void)other.ask(room,"room.snapshot");
    check(history.client.observe().pid==pid && other.client.observe().pid==pid,"different formal host");
    ArchiveLock lock(profile);
    for (int i=0;i<5;++i) {
        auto at=Clock::now();
        (void)other.ask(room,"room.snapshot");
        const auto idle=ms(at);
        at=Clock::now();
        const auto baseline=history.ask(page(sub),"messages.page");
        const auto page_ms=ms(at);
        check(baseline.at("records").size()==64,"incomplete baseline archive page");
        lock.sql("BEGIN EXCLUSIVE");
        at=Clock::now();
        (void)other.ask(room,"room.snapshot");
        const auto lock_only=ms(at);
        const auto start=Clock::now();
        auto first=history.post(page(sub));
        std::this_thread::sleep_for(15ms);
        const auto second_start=Clock::now();
        auto second=other.post(room);
        std::string phase="available";
        try { (void)management::local_request(profile,R"({"v":1,"op":"status"})",12ms); }
        catch (const std::system_error& error) {
            const std::string message=error.what();
            phase=message.substr(0,message.find(':'))+"("+std::to_string(error.code().value())+")";
        }
        (void)other.receive(second,"room.snapshot");
        const auto second_ms=ms(second_start);
        std::this_thread::sleep_until(start+85ms);
        const auto lock_ms=ms(start);
        lock.sql("ROLLBACK");
        const auto reply=history.receive(first);
        const auto page_event=reply.at("event").get<std::string>();
        if (page_event=="messages.page") check(reply==baseline,"same watermark returned a different history page");
        else check(page_event=="management.error" && lock_ms>=150,"unexpected locked page result");
        std::cout << Json{{"probe","formal"},{"pid",pid},{"idleRoomMs",idle},{"idlePageMs",page_ms},{"records",baseline.at("records").size()},{"lockedRoomAloneMs",lock_only},
            {"pageLockMs",lock_ms},{"secondRoomMs",second_ms},{"bothCompleteByMs",ms(start)},{"lockedPageEvent",page_event},{"pipeProbe",phase}}.dump() << '\n';
    }
    const auto state=other.ask({{"type","state.read"},{"topic","run"}},"state.snapshot");
    check(state.at("run").is_null(),"read-only windows started a conversation");
}
// SQLite 仅在正式导出页的历史查询中模拟慢存储，其余查询原样执行。
struct Gate {
    std::binary_semaphore entered{0},resume{0};
    std::atomic_bool armed=false;
    std::atomic<DWORD> business_thread=0;
};
Gate gate;
// 只暂停已登记分页请求的首个真实查询，独立的宿主业务线程照常推进。
int SQLITE_CALLBACK trace_page(unsigned,void*,void* prepared,void*) {
    if (!gate.armed || GetCurrentThreadId()==gate.business_thread) return 0;
    auto* statement=static_cast<sqlite3_stmt*>(prepared);
    if (sqlite3_stmt_readonly(statement) && sqlite3_column_count(statement)>0 && gate.armed.exchange(false)) {
        gate.entered.release();
        (void)gate.resume.try_acquire_for(3500ms);
    }
    return 0;
}
// 只在固定后端的验收进程安装 SQLite 观察回调。
int SQLITE_CALLBACK install(sqlite3* db,char**,const sqlite3_api_routines*) {
    return sqlite3_trace_v2(db,SQLITE_TRACE_STMT,trace_page,nullptr);
}
// 在验收进程内管理 SQLite 观察器的有效期，包含之后才创建的分页连接。
struct ArchiveObserver {
    using Entry=void(SQLITE_CALLBACK*)();
    const Entry entry=reinterpret_cast<Entry>(install);
    // 只在独立的固定模型验收进程注册。
    ArchiveObserver() { check(sqlite3_auto_extension(entry)==SQLITE_OK,"SQLite observer registration failed"); }
    // 即使断言失败，也只归还本用例安装的扩展。
    ~ArchiveObserver() { sqlite3_cancel_auto_extension(entry); }
};
// 汇总同一回合的真实 Trace 时钟，以固定后端退出为起点，仅输出毫秒间隔。
// 步骤：按原回合过滤 → 读取模型、回合与写入事件时间 → 换算同一单调时钟上的间隔。
Json progress(const fs::path& trace,std::uint64_t session,std::uint64_t turn) {
    std::ifstream input(trace);
    std::string line;
    std::int64_t backend=-1,model=-1,exit=-1,delivery=-1;
    while (std::getline(input,line)) {
        const auto event=Json::parse(line);
        if (event.value("session",std::uint64_t{})!=session || event.value("run",std::uint64_t{})!=turn) continue;
        const auto& kind=event.at("kind");
        if (kind=="model.exited") { backend=event.at("finishedNs"); model=event.at("timeNs"); }
        else if (kind=="run.exited") exit=event.at("timeNs");
        else if (kind=="dialogue.reply_delivered") delivery=event.at("timeNs");
    }
    check(backend>=0 && model>=backend && exit>=model && delivery>=backend,"incomplete native progress trace");
    return {{"modelExitAfterBackendMs",(model-backend)/1'000'000.0},{"runExitAfterBackendMs",(exit-backend)/1'000'000.0},
        {"deliveryAfterBackendMs",(delivery-backend)/1'000'000.0}};
}
// 用相同常驻入口和固定模型测量 SQL 阻塞期间模型退出、回复入库及第二窗口回包。
// 步骤：接纳对话并等待固定后端 → 在导出页实际查询内暂停 → 核对 Trace → 放行并验证原消息收到唯一回复。
void worker(const fs::path& root) {
    fs::create_directories(root/"packages");
    const auto profile=root/"profile";
    fs::path trace;
    std::binary_semaphore started{0},finish{0};
    ArchiveObserver observer;
    std::atomic_int code=-1;
    // 固定后端只替换模型响应，SQLite、应用业务线程和管道皆由常驻服务创建。
    std::jthread server([&](std::stop_token stop) {
        code=management::serve_resident(profile,"controlled",[&] {
            gate.business_thread=GetCurrentThreadId();
            auto app=std::make_unique<app::Application>(model::Config{},root/"packages",profile,
                model::Backend{[&](const auto&,const auto&) {
                    started.release();
                    check(finish.try_acquire_for(5s),"model test gate");
                    return model::Response{{model::Role::assistant,"固定回执"}};
                }},app::ApplicationRunConfig{.trace_directory=root/"trace"});
            trace=app->trace_file();
            return app;
        },stop);
    });
    Window history(profile,"controlled"),other(profile,"controlled");
    const auto ready_start=Clock::now();
    while (!other.ask({{"type","dialogue.read"},{"command",""},{"revision",""}},"dialogue.snapshot").at("accepting").get<bool>())
        check(ms(ready_start)<5000,"resident never accepted dialogue");
    (void)history.ask({{"type","messages.subscribe"}},"messages.subscribed");
    const auto sent=other.ask({{"type","dialogue.submit"},{"command","1"},{"submission","archive-work"},{"text","核对这项工作"}},"dialogue.receipt");
    check(started.try_acquire_for(4s),"fixed task not started");
    auto sub=history.ask({{"type","messages.subscribe"}},"messages.subscribed");
    gate.armed=true;
    auto first=history.post(page(sub));
    check(gate.entered.try_acquire_for(3s),"actual historical SQL not reached");
    const auto start=Clock::now();
    auto second=other.post({{"type","room.read"}});
    auto poll=history.post({{"type","dialogue.read"},{"command",""},{"revision",""}});
    auto same_window=history.post({{"type","room.read"}});
    finish.release();
    long long released_ms=0;
    std::binary_semaphore rooms_done{0};
    bool independent=false;
    // 此时已进入真实分页 SQL；等两扇窗的房间均有回包才放行，超时释放以留下可读断言。
    std::jthread release([&] {
        independent=rooms_done.try_acquire_for(2s);
        std::this_thread::sleep_until(start+420ms);
        released_ms=ms(start);
        gate.resume.release();
    });
    (void)other.receive(second,"room.snapshot");
    const auto second_ms=ms(start);
    (void)history.receive(same_window,"room.snapshot");
    rooms_done.release();
    release.join();
    check(independent,"published snapshots in the same or second client waited for archive SQL");
    (void)history.receive(first,"messages.page");
    (void)history.receive(poll,"dialogue.snapshot");
    Json rows;
    do {
        sub=history.ask({{"type","messages.subscribe"}},"messages.subscribed");
        rows=history.ask(page(sub),"messages.page").at("records");
        check(ms(start)<5500,"durable reply missing");
    } while (rows.size()<2);
    const auto& reply=rows.at(0);
    check(rows.size()==2 && reply.at("replyTo")==sent.at("receipt").at("storedMessage") &&
        reply.at("receipt").at("state")=="delivered","wrong original or duplicated delivery");
    server.request_stop();
    server.join();
    check(code==0,"resident failed to exit");

    auto report=progress(trace,std::stoull(reply.at("session").get<std::string>()),std::stoull(reply.at("turn").get<std::string>()));
    report.update(Json{{"probe","worker"},{"controlledSqlMs",released_ms},{"secondRoomMs",second_ms},{"bothRoomsBeforeSqlExit",independent},{"rows",rows.size()}});
    std::cout << report.dump() << '\n';
}
}
// 通过已建表的档案入口生成普通聊天历史，分别核对正式进程与固定模型的常驻路径。
// 步骤：隔离目录与离线配置 → 在正式本体测两窗读回 → 正常退出 → 固定模型复核工作进展。
int wmain(int argc,wchar_t** argv) {
    try {
        if (argc!=3) return 2;
        const auto root=fs::path(argv[2])/std::to_string(GetCurrentProcessId())/std::to_string(GetTickCount64());
        const auto profile=root/"data",packages=root/"packages",config=root/"offline.json";
        fs::create_directories(packages);
        std::ofstream(config) << R"({"provider":"qwen","base_url":"https://offline.invalid","model":"fixture","api_key_env":"DFY_ARCHIVE_TIMING_UNUSED","timeout_ms":2468})";
        {
            app::MessageStore store(profile);
            std::string text;
            for (int i=0;i<20;++i) text+="整理今日项目进展，确认跑通的数据与待复验的问题。";
            for (int i=0;i<128;++i) {
                const auto source=store.put("desktop","fixture-"+std::to_string(i),{{"sender","user"},{"route","send"},{"text",text}},{{"state","accepted"}});
                store.put("main","reply-"+std::to_string(i),{{"sender","assistant"},{"route","reply"},{"text","已核对记录。"},
                    {"replyTo",std::to_string(source.message.id)}},{{"state","delivered"}});
            }
        }
        test::ResidentProcess resident(argv[1],config,packages,profile);
        formal(profile,config,packages,resident.pid());
        resident.stop();
        worker(root/"fixed");
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
