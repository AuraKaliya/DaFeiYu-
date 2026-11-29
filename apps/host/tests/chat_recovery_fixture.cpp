#include "application.hpp"
#include "main_messages.hpp"
#include <winsqlite/winsqlite3.h>
#include <atomic>
#include <thread>
#include <set>

namespace {
using namespace dfy;
using Json=nlohmann::json;
using Path=std::filesystem::path;
// 对独立验收档案执行固定故障注入，真实 SQLite 事务负责回滚。
void fixture_sql(const Path& data,const char* statement) {
    sqlite3* raw=nullptr;
    const auto path=(data/"main-conversation.sqlite3").u8string();
    const auto opened=sqlite3_open(reinterpret_cast<const char*>(path.c_str()),&raw);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
    if (opened!=SQLITE_OK || sqlite3_exec(raw,statement,nullptr,nullptr,nullptr)!=SQLITE_OK)
        throw std::runtime_error("failed to configure fixture database");
}
// 按指定推进范围等待被测试的回合，旧实例可在队首尚未启动处停止。
template<class Advance> void drain(app::Application& app,Advance advance) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(6);
    while (app.conversation().busy()) {
        advance();
        if (std::chrono::steady_clock::now()>end) throw std::runtime_error("fixture turn did not finish");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
// 让真实回合已接纳且回复实写，同时使旧输入的落盘回执停在 dispatching。
// 步骤：阻塞接纳回执 → 提交原件并实际排队下一条 → 只推进原回合 → 核验崩溃边界。
void before_restart(const Path& data,app::Application& application,app::MessageStore& db,const std::string& instance,bool pending_reply) {
    const std::string states=pending_reply ? "('accepted','delivered')" : "('accepted')";
    const auto rule="CREATE TRIGGER hold_receipt BEFORE INSERT ON receipts WHEN json_extract(NEW.body,'$.state') IN "+states+
        " BEGIN SELECT RAISE(ABORT,'test write failure'); END";
    fixture_sql(data,rule.c_str());
    auto& channel=*application.main_messages();
    channel.terminal("in-flight","first fixed input");
    const auto run=application.conversation().status().value();
    const auto envelope=app::user_envelope("enqueue","second fixed input",instance,{run.session,run.turn});
    const auto original=db.put("desktop","queue-2",envelope,{{"state","pending"}});
    if (channel.deliver(original.message.id,envelope,original.message.utc_ms).at("state")!="queued")
        throw std::runtime_error("second submission never reached the queue");
    drain(application,[&]{application.conversation().advance();});
    if (db.find("terminal","in-flight")->receipt.at("state")!="dispatching" || db.page(true,0,db.watermark(),8).records.size()!=(pending_reply ? 2u : 3u))
        throw std::runtime_error("old turn did not leave one durable reply and its uncertain input");
}
// 在新进程恢复队列，第三个进程再次检查已结算档案。
// 步骤：确认未知输入与暂停队列 → 显式恢复并推进 → 独立核对原件和渠道行。
void restart(const Path& data,app::Application& application,app::MessageStore& db,bool resume,bool pending_reply) {
    if (db.find("terminal","in-flight")->receipt.at("state")!="unknown") throw std::runtime_error("in-flight input replayed");
    const auto& queue=application.conversation().display();
    if (resume) {
        application.advance();
        if (application.conversation().busy() || !queue.queue_paused || queue.queue.size()!=1 || db.find("desktop","queue-2")->receipt.at("state")!="queued")
            throw std::runtime_error("original queue did not recover paused");
        fixture_sql(data,"DROP TRIGGER hold_receipt");
        if (!application.resume_dialogue_queue(queue.queue.front().message)) throw std::runtime_error("queue did not resume");
        application.advance();
        drain(application,[&]{application.advance();});
    }
    application.advance();
    const auto rows=db.page(true,0,db.watermark(),8).records;
    std::set<std::string> parents;
    for (const auto& row:rows) if (row.source=="main") parents.insert(row.envelope.at("replyTo").get<std::string>());
    std::set expected{std::to_string(db.find("desktop","queue-2")->id)};
    if (!pending_reply) expected.insert(std::to_string(db.find("terminal","in-flight")->id));
    if (!queue.queue.empty() || rows.size()!=2+expected.size() || parents!=expected || db.find("desktop","queue-2")->receipt.at("state")!="accepted")
        throw std::runtime_error("restart changed durable replies or admitted the same input twice");
}
// 在同一进程解除回执写入约束，确认补写只更新原回执。
// 步骤：拦截接纳回执 → 连续重试原件 → 解锁后查原回执和回复数。
void retry_receipt(const Path& data,app::Application& application,app::MessageStore& db) {
    fixture_sql(data,"CREATE TRIGGER hold_receipt BEFORE INSERT ON receipts WHEN json_extract(NEW.body,'$.state')='accepted' "
        "BEGIN SELECT RAISE(ABORT,'test write failure'); END");
    application.main_messages()->terminal("receipt-1","fixed reply");
    drain(application,[&]{application.advance();});
    for (int i=0;i<2;++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(260));
        application.main_messages()->flush();
    }
    if (db.find("terminal","receipt-1")->receipt.at("state")!="dispatching") throw std::runtime_error("receipt gate failed");
    fixture_sql(data,"DROP TRIGGER hold_receipt");
    application.main_messages()->finish();
    if (db.find("terminal","receipt-1")->receipt.at("state")!="accepted" || db.page(true,0,db.watermark(),8).records.size()!=2)
        throw std::runtime_error("receipt retry duplicated the turn or reply");
}
// 分别在文件打开和旧库迁移处制造确定性失败，保留现场供 CLI 核验。
// 步骤：构造故障档案 → 重开数据库 → 确认故障传播。
void initialization_failures(const Path& root) {
    for (const bool migration : {false,true}) {
        const auto data=root/(migration ? "migration" : "open");
        std::filesystem::create_directories(data);
        if (migration) fixture_sql(data,"PRAGMA user_version=1");
        else std::filesystem::create_directory(data/"main-conversation.sqlite3");
        app::SoftwareLog log(data,app::SoftwareRole::host);
        log.bind(app::new_host_instance());
        try { app::MessageStore store(data,&log); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("invalid database unexpectedly opened");
    }
}
}
// 每次调用启动全新的本体、档案连接与软件写入器，固定模型按调用计数。
// 步骤：选择故障或重启现场 → 绑定同一档案 → 验证真实调用数与渠道记录。
void run_chat_recovery_phase(std::wstring_view phase,const Path& data) {
    if (phase==L"database") { initialization_failures(data); return; }
    const bool pending_reply=phase.ends_with(L"-pending");
    if (pending_reply) phase.remove_suffix(std::wstring_view(L"-pending").size());
    const auto instance=app::new_host_instance();
    app::SoftwareLog log(data,app::SoftwareRole::host);
    log.bind(instance);
    auto db=std::make_shared<app::MessageStore>(data,&log);
    std::atomic_uint calls=0;
    app::Application application({},data/"empty",data,model::Backend{[&](const auto&,const auto&) {
        ++calls;
        return model::Response{{model::Role::assistant,"fixed answer"}};
    }});
    application.bind_messages(db,instance,&log);
    if (!application.trace_file().empty()) throw std::runtime_error("unexpected AgentTraceLog");
    if (phase==L"before") before_restart(data,application,*db,instance,pending_reply);
    else if (phase==L"after" || phase==L"again") restart(data,application,*db,phase==L"after",pending_reply);
    else if (phase==L"receipt") retry_receipt(data,application,*db);
    else throw std::invalid_argument("unknown fixture phase");
    if (calls!=(phase==L"again" ? 0u : 1u)) throw std::runtime_error("unexpected model entry count");
}
