#include "../../../tests/decision_input.hpp"
#include "legacy_memory_schema.hpp"
#include "application.hpp"
#include "main_messages.hpp"
#include "software_log_read.hpp"
#include "management/resident.hpp"
#include "management/protocol.hpp"
#include "management/local_pipe.hpp"
#include <winsqlite/winsqlite3.h>
#include <windows.h>
#include <iostream>
#include <thread>
#include <semaphore>
#include <utility>

// 在独立进程中执行指定的旧实例、恢复实例或写盘故障验收。
void run_chat_recovery_phase(std::wstring_view phase,const std::filesystem::path& data);
namespace {
using namespace dfy;
using Json = nlohmann::json;
// 推进真实应用直到指定的持久事实出现，模型由同步计数的固定替身提供。
template<class Predicate>
void until(app::Application& application, Predicate done) {
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(12);
    while (!done()) {
        application.advance_plugins();
        application.conversation().advance();
        if (std::chrono::steady_clock::now()>end) throw std::runtime_error("recovery timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
// 由另一条系统 SQLite 连接阻塞写入，测试作用域结束后解除。
struct WriteLock {
    sqlite3* db = nullptr;
    // 读取相同文件并取得保留写锁，主连接仍可观察旧水位。
    explicit WriteLock(const std::filesystem::path& profile) {
        const auto name = (profile/"main-conversation.sqlite3").u8string();
        if (sqlite3_open(reinterpret_cast<const char*>(name.c_str()),&db)!=SQLITE_OK ||
            sqlite3_exec(db,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) throw std::runtime_error("cannot acquire fixture write lock");
    }
    // 退出未提交的测试事务。
    ~WriteLock() { sqlite3_close(db); }
};

// 管道已确认原文后阻塞业务写盘，同一窗口和重连窗口都必须能查回最终接纳。
// 步骤：暂停真实业务线程 → 从管道提交并加写锁 → 同号查回等待 → 解锁后复查两窗及调用数。
void command_recovery(const std::filesystem::path& data) {
    auto db = std::make_shared<app::MessageStore>(data);
    std::atomic_uint calls{0}, ticks{0};
    std::atomic_bool pause{false};
    std::binary_semaphore parked(0), resume(0);
    management::Host host([&] {
        return std::make_unique<app::Application>(model::Config{},data/"empty",data,model::Backend{[&](const auto&,const auto&) {
            ++calls;
            return model::Response{{model::Role::assistant,"fixed"}};
        }});
    },[&](auto&) {
        if (pause.exchange(false)) { parked.release(); if (!resume.try_acquire_for(std::chrono::seconds(8))) throw std::runtime_error("gate expired"); }
        ++ticks;
    },nullptr,db,"fixture");
    const auto first = host.open_client(), second = host.open_client();
    management::LocalPipe pipe(data);
    std::jthread server([&](std::stop_token stop) {
        while (!stop.stop_requested()) pipe.serve_one(std::chrono::milliseconds(50),[&](const std::string& body) {
            const auto request = Json::parse(body);
            return Json{{"v",1},{"result",management::dispatch(&host,request.at("body"),request.at("client"))}}.dump();
        });
    });
    const auto call = [&](const std::string& client, Json body) {
        body.update(Json{{"request","native"},{"version","1"}});
        return management::resident_request(data,{{"op","request"},{"client",client},{"body",body}}).at("receipt").get<Json>();
    };
    const Json submit{{"type","dialogue.submit"},{"command","1"},{"text","locked original"},{"submission","original"}};
    const Json read{{"type","dialogue.read"},{"command","1"},{"revision",""}};
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(15);
    while (!host.dialogue().display && std::chrono::steady_clock::now()<end) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    pause = true;
    if (!parked.try_acquire_for(std::chrono::seconds(3))) throw std::runtime_error("worker did not reach admission gate");
    const auto admitted = call(first,submit);
    {
        WriteLock lock(data);
        const auto before = ticks.load();
        resume.release();
        while (ticks<=before+1 && std::chrono::steady_clock::now()<end) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (admitted.at("state")!="queued" || call(first,read).at("state")!="queued" || call(second,submit).at("state")!="queued" || calls)
            throw std::runtime_error("locked command lost its pending identity");
    }
    while (calls==0 && std::chrono::steady_clock::now()<end) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Json receipt;
    do {
        receipt = call(first,read);
        if (receipt.at("state")=="accepted") break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    } while (std::chrono::steady_clock::now()<end);
    if (receipt.at("state")!="accepted" || receipt.at("storedMessage")!=admitted.at("storedMessage") ||
        call(first,submit)!=receipt || call(second,read)!=receipt || calls!=1)
        throw std::runtime_error("original command remained queued after durable acceptance");
    for (const auto state : {"cancelled","closed","unknown"}) {
        db->update(std::stoll(admitted.at("storedMessage").get<std::string>()),{{"state",state}});
        if (call(first,read).at("state")=="accepted") throw std::runtime_error("terminal receipt misreported as accepted");
    }
}

// 工具收到待写回执后换调用号重提同文，核实等待中和补写后的查询都沿原投递。
// 步骤：持有数据库写锁 → 在首份回执处控制补写时机 → 核对两次工具回执、最终文本和渠道行数。
void repeated_reply(const std::filesystem::path& data, bool recover_before_retry,app::SoftwareLog& log) {
    using namespace model;
    auto store = std::make_shared<app::MessageStore>(data);
    std::vector<Json> receipts;
    std::atomic_bool first_received = false;
    std::binary_semaphore resume(0);
    const std::string answer = "材料已经收到。";
    app::Application application({},data/"empty",data,Backend{[&](const auto&,const Request& request) -> Response {
        const auto& last = dfy::test::business_messages(request).back();
        if (last.role == Role::tool) {
            receipts.push_back(Json::parse(last.content.substr(last.content.find('{'))));
            if (receipts.size() == 2) return {{Role::assistant,answer}};
            first_received = true;
            if (!resume.try_acquire_for(std::chrono::seconds(8))) throw std::runtime_error("reply fixture gate expired");
        }
        return {{Role::assistant,"",{{receipts.empty() ? "first" : "retry","main_reply",Json{{"text",answer}}.dump()}}},FinishReason::tool_calls};
    }});
    application.bind_messages(store,"reply-test",&log);
    auto& channel = *application.main_messages();
    unsigned notifications = 0;
    channel.on_reply([&](const std::string&) { ++notifications; });
    channel.terminal("original","收到材料了吗？");
    {
        WriteLock lock(data);
        until(application,[&] { return first_received.load(); });
        if (!recover_before_retry) {
            resume.release();
            until(application,[&] { return !application.conversation().busy(); });
        }
    }
    channel.finish();
    if (recover_before_retry) {
        resume.release();
        until(application,[&] { return !application.conversation().busy(); });
    }
    const auto rows = store->page(true,0,store->watermark(),8).records;
    if (rows.size()!=2 || notifications!=1 || rows.front().envelope.at("text")!=answer || receipts.size()!=2 ||
        receipts[0].at("state")!="pending" || receipts[1].at("state")!=(recover_before_retry ? "delivered" : "pending") ||
        receipts[0].at("delivery")!=rows.front().submission || receipts[1].at("delivery")!=rows.front().submission ||
        (recover_before_retry && receipts[1].at("message")!=std::to_string(rows.front().id)))
        throw std::runtime_error("same original reply received different delivery IDs or channel messages");
}

// 关闭 Trace 并在软件日志中按原提交和投递号验证写锁期间待补、解锁后唯一实写。
void verify_reply_retry_log(const std::filesystem::path& data,bool recover_early) {
    {
        app::SoftwareLog log(data,app::SoftwareRole::host);
        repeated_reply(data,recover_early,log);
    }
    std::string delivery;
    unsigned pending=0,committed=0,reused=0;
    app::scan_software_logs(data/"logs",[&](const auto&,auto,const Json& row) {
        if (row.value("type","")!="chat.main" || !row.at("event").get_ref<const std::string&>().starts_with("reply.")) return;
        const auto& content=row.at("content");
        if (content.at("submission")!="original" || content.at("source")!="terminal" || content.at("message")!=1)
            throw std::runtime_error("pending or late reply lost its original submission");
        if (delivery.empty()) delivery=content.at("delivery");
        if (content.at("delivery")!=delivery) throw std::runtime_error("delivery changed at retry");
        if (row.at("event")=="reply.pending") {
            if (committed || row.at("level")!="warn" || content.contains("channelMessage")) throw std::runtime_error("unconfirmed write claimed delivery");
            ++pending;
        } else if (row.at("event")=="reply.committed") {
            if (!pending || content.at("channelMessage")!=2) throw std::runtime_error("commit did not match the durable channel message");
            ++committed;
        } else if (row.at("event")=="reply.reused") {
            if (content.at("state")!=(recover_early ? "delivered" : "pending") || content.contains("channelMessage")!=recover_early)
                throw std::runtime_error("reuse misreported original delivery state");
            ++reused;
        }
    });
    if (pending!=1 || committed!=1 || reused!=2) throw std::runtime_error("expected one pending write, one commit and two same-text reuses");
}
// 同一运行中，两条已分别送模的原话可以各收到一条相同的答复。
// 步骤：送达首次发言 → 在原回合补充新问题 → 核对两条渠道发言各自的来源与投递号。
void separate_reply_sources(const std::filesystem::path& data) {
    using namespace model;
    const std::string answer = "收到了。";
    auto store = std::make_shared<app::MessageStore>(data);
    std::atomic_bool first_delivered = false;
    std::binary_semaphore resume(0);
    app::Application application({},data/"empty",data,Backend{[&](const auto&,const Request& request) -> Response {
        const auto& last = dfy::test::business_messages(request).back();
        if (last.role == Role::tool) {
            if (!first_delivered.exchange(true) && !resume.try_acquire_for(std::chrono::seconds(8)))
                throw std::runtime_error("supplement gate expired");
            return {{Role::assistant,answer}};
        }
        const auto call = first_delivered.load() ? "answer-second" : "answer-first";
        return {{Role::assistant,"",{{call,"main_reply",Json{{"text",answer}}.dump()}}},FinishReason::tool_calls};
    }});
    application.bind_messages(store,"reply-test",nullptr);
    auto& channel = *application.main_messages();
    channel.terminal("original","第一批收到没？");
    until(application,[&] { return first_delivered.load(); });
    const auto status = application.conversation().status().value();
    const auto second = app::user_envelope("append","第二批呢？","reply-test",{status.session,status.turn});
    const auto saved = store->put("desktop","second",second,{{"state","pending"}});
    if (channel.deliver(saved.message.id,second,saved.message.utc_ms).at("state") != "waiting") throw std::runtime_error("supplement not admitted");
    resume.release();
    until(application,[&] { return !application.conversation().busy(); });

    const auto rows = store->page(true,0,store->watermark(),8).records;
    if (rows.size()!=4 || rows[0].envelope.at("text")!=answer || rows[2].envelope.at("text")!=answer ||
        rows[0].submission==rows[2].submission || rows[0].envelope.at("replyTo")!=std::to_string(saved.message.id) ||
        rows[2].envelope.at("replyTo")!=std::to_string(rows[3].id))
        throw std::runtime_error("distinct reply sources shared a delivery");
}

// 真人补充已签收时，上一份请求提出的主聊天发言留在工具回执内。
// 步骤：启动原请求后立即追加纠正 → 固定返回旧发言 → 核对新模型输入和最终渠道正文。
void corrected_reply(const std::filesystem::path& data) {
    using namespace model;
    auto store = std::make_shared<app::MessageStore>(data);
    std::vector<Request> received;
    app::Application application({},data/"empty",data,Backend{[&](const auto&,const Request& request) -> Response {
        received.push_back(request);
        if (received.size()==1)
            return {{Role::assistant,"",{{"old","main_reply",R"({"text":"发给甲。"})"}}},FinishReason::tool_calls};
        return {{Role::assistant,"改发给乙。"}};
    }});
    application.bind_messages(store,"reply-test",nullptr);
    auto& channel = *application.main_messages();
    channel.terminal("original","发给甲。");
    const auto status = application.conversation().status().value();
    const auto correction = app::user_envelope("append","先改成乙。","reply-test",{status.session,status.turn});
    const auto saved = store->put("desktop","correction",correction,{{"state","pending"}});
    if (channel.deliver(saved.message.id,correction,saved.message.utc_ms).at("state")!="waiting") throw std::runtime_error("correction not admitted");
    until(application,[&] { return !application.conversation().busy(); });

    const auto rows = store->page(true,0,store->watermark(),8).records;
    if (received.size()!=2 || dfy::test::business_messages(received.back()).back().content!="先改成乙。" ||
        rows.size()!=3 || rows.front().envelope.at("text")!="改发给乙。" || rows.front().envelope.at("replyTo")!=std::to_string(saved.message.id))
        throw std::runtime_error("stale main reply reached channel before a fresh decision");
}

// 重开原库时核对四种崩溃边界，之后阻塞真实写盘并核对最终投递次数。
// 步骤：准备不同的已提交状态 → 验证重启归属与原队列 → 验证交付前失败 → 验证输出补写。
void verify(const std::filesystem::path& data) {
    app::SoftwareLog log(data,app::SoftwareRole::host);
    const auto instance=app::new_host_instance();
    log.bind(instance);
    const agent::RunId old_run{3,9};
    {
        app::MessageStore old(data);
        for (const auto& [id,route,state] : {std::tuple{"safe","send","pending"},{"uncertain","send","dispatching"},
            {"stale","append","pending"},{"queued","enqueue","queued"},{"maybe-in-model","append","waiting"}}) {
            const auto envelope = app::user_envelope(route,id,"old",std::string_view(route)=="send" ? agent::RunId{} : old_run,
                std::string_view(id)=="queued" ? std::optional<std::int64_t>{1234} : std::nullopt);
            old.put("desktop",id,envelope,{{"state",state},{"instance","old"},{"session","3"},{"turn","9"},{"nativeMessage","1"}});
        }
    }
    // 原版本已经保留原文和回执，但尚无待办索引。用同一结构验证真实升级事务。
    {
        sqlite3* legacy = nullptr;
        const auto path = (data/"main-conversation.sqlite3").u8string();
        if (sqlite3_open(reinterpret_cast<const char*>(path.c_str()),&legacy)!=SQLITE_OK) throw std::runtime_error("legacy fixture open failed");
        std::unique_ptr<sqlite3,decltype(&sqlite3_close)> close(legacy,&sqlite3_close);
        const auto schema="BEGIN;"+dfy::tests::drop_later_memory_schema+"DROP TABLE outbox; DROP TABLE task_understanding; DROP TABLE reflection_progress; DROP TABLE task_observation;"
            "DROP TABLE task_memory; DROP TABLE experience_review; DROP TABLE main_experience; DROP TABLE memory_review; DROP TABLE personal_memory;"
            "ALTER TABLE conversation RENAME TO current_conversation; CREATE TABLE conversation(id TEXT NOT NULL);"
            "INSERT INTO conversation SELECT id FROM current_conversation; DROP TABLE current_conversation; PRAGMA user_version=1; COMMIT;";
        if (sqlite3_exec(legacy,schema.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK)
            throw std::runtime_error("legacy fixture schema failed");
    }
    auto db = std::make_shared<app::MessageStore>(data,&log);
    std::atomic_uint calls{0};
    const auto stored = db->find("desktop","safe")->utc_ms;
    std::vector<std::optional<std::int64_t>> times;
    std::vector<std::uint64_t> origins;
    app::Application application({},data/"plugins",data,model::Backend{[&](const auto&,const model::Request& request) {
        const auto& message = dfy::test::business_messages(request).back();
        times.push_back(message.event_utc_ms);
        origins.push_back(message.source_message);
        ++calls;
        return model::Response{{model::Role::assistant,"fixed answer"}};
    }});
    application.bind_messages(db,instance,&log);
    const auto& queue = application.conversation().display();
    if (db->find("desktop","uncertain")->receipt.at("state")!="unknown" || db->find("desktop","maybe-in-model")->receipt.at("state")!="unknown" ||
        db->find("desktop","stale")->receipt.at("state")!="stale" || !queue.queue_paused || queue.queue.size()!=1 || calls!=0)
        throw std::runtime_error("restart replayed an unknown effect or lost a queued message");
    until(application,[&] { return calls==1 && !application.conversation().busy(); });
    if (db->find("desktop","safe")->receipt.at("state")!="accepted" || !application.resume_dialogue_queue(queue.queue.front().message))
        throw std::runtime_error("safe pending send or paused queue was lost");
    until(application,[&] { return calls==2 && !application.conversation().busy(); });
    if (times.size()!=2 || times[0]!=stored || times[1]!=1234) throw std::runtime_error("restart changed the original input times");
    if (!std::cmp_equal(origins[0],db->find("desktop","safe")->id) || !std::cmp_equal(origins[1],db->find("desktop","queued")->id))
        throw std::runtime_error("restart changed the original channel messages");
    if (db->find("desktop","queued")->receipt.at("state")!="accepted") throw std::runtime_error("resumed queue did not start once");

    const auto envelope = app::user_envelope("send","locked",{}, {});
    const auto original = db->put("desktop","locked",envelope,{{"state","pending"}});
    {
        WriteLock lock(data);
        auto& channel = *application.main_messages();
        if (channel.deliver(original.message.id,envelope,original.message.utc_ms).at("state")!="pending" || calls!=2 ||
            db->watermark()!=original.message.revision) throw std::runtime_error("write failure started a model call");
        std::this_thread::sleep_for(std::chrono::milliseconds(260));
        channel.flush();
        if (calls!=2) throw std::runtime_error("retry started a turn before dispatch marker commit");
    }
    until(application,[&] { return calls==3 && !application.conversation().busy(); });
    const auto prior = db->watermark();
    application.main_messages()->terminal("out","output while locked");
    {
        WriteLock lock(data);
        until(application,[&] { return calls==4 && !application.conversation().busy(); });
        if (db->page(true,0,db->watermark(),1).records.front().source!="terminal" ||
            !application.conversation().display().turns.back().answer.empty()) throw std::runtime_error("failed output write published");
    }
    application.main_messages()->finish();
    if (db->watermark()<=prior || db->page(true,0,db->watermark(),1).records.front().source!="main" || calls!=4 ||
        !db->unfinished(0).empty() || application.conversation().display().turns.back().answer!="fixed answer")
        throw std::runtime_error("verified output did not finish writing exactly once");

    {
        WriteLock lock(data);
        bool failed=false;
        try { application.main_messages()->terminal("before-store","first insert blocked"); }
        catch (const std::runtime_error&) { failed=true; }
        if (!failed || db->find("terminal","before-store") || calls!=4) throw std::runtime_error("failed insert entered a turn");
    }
    application.main_messages()->terminal("before-store","first insert blocked");
    until(application,[&] { return calls==5 && !application.conversation().busy(); });
}
}
// 用独立数据目录验证重开和失败恢复，不连接真实模型。
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc==3) {
            if (std::wstring_view(argv[1])==L"writes") verify(argv[2]);
            else run_chat_recovery_phase(argv[1],argv[2]);
            return 0;
        }
        if (argc!=2) return 2;
        const auto root = std::filesystem::path(argv[1])/std::to_string(GetCurrentProcessId())/std::to_string(GetTickCount64());
        verify(root/"restart");
        command_recovery(root/"window");
        verify_reply_retry_log(root/"retry-pending",false);
        verify_reply_retry_log(root/"retry-delivered",true);
        separate_reply_sources(root/"reply-sources");
        corrected_reply(root/"corrected-reply");
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
