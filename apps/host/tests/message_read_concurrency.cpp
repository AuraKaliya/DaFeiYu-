#include "management/host.hpp"
#include "management/protocol.hpp"
#include "message_store.hpp"
#include <winsqlite/winsqlite3.h>
#include <exception>
#include <semaphore>
#include <thread>
#include <utility>

namespace {
using namespace dfy;
using Json = nlohmann::json;
using namespace std::chrono_literals;

struct ReadProbe {
    std::binary_semaphore entered{0}, resume{0};
    bool pause = true;
    unsigned statements = 0;
};
thread_local ReadProbe* active_probe = nullptr;

// 在指定读线程的第一条真实 SQL 处暂停，以便另一窗口同时读取本体状态。
int SQLITE_CALLBACK trace_read(unsigned, void*, void*, void*) {
    if (!active_probe) return 0;
    ++active_probe->statements;
    if (std::exchange(active_probe->pause,false)) {
        active_probe->entered.release();
        active_probe->resume.acquire();
    }
    return 0;
}

// 仅对该测试进程新建的 SQLite 连接安装观察器。
int SQLITE_CALLBACK watch_archive(sqlite3* db, char**, const sqlite3_api_routines*) {
    return sqlite3_trace_v2(db,SQLITE_TRACE_STMT,trace_read,nullptr);
}
}

// 经分页、状态轮询、原号回查及相同命令重试，检验慢读库时另一窗口仍有响应。
// 步骤：启用真实 SQLite 观察 → 暂停指定查询 → 从另一线程取状态 → 核对原回执。
void verify_archive_reads(const std::filesystem::path& root) {
    const auto entry = reinterpret_cast<void(SQLITE_CALLBACK*)()>(watch_archive);
    if (sqlite3_auto_extension(entry)!=SQLITE_OK) throw std::runtime_error("could not register archive observer");
    auto db = std::make_shared<app::MessageStore>(root);
    sqlite3_cancel_auto_extension(entry);
    management::Host host([&] {
        return std::make_unique<app::Application>(model::Config{},root/"plugins",root,
            model::Backend{[](const auto&,const auto&) { return model::Response{{model::Role::assistant,"fixed"}}; }});
    },{},nullptr,db,"original");
    const auto client = host.open_client();
    const auto deadline = std::chrono::steady_clock::now()+10s;
    const auto wait_ready = [&](bool finished) {
        for (;;) {
            const auto view=host.dialogue(0,client);
            if (view.accepting && (!finished || (view.display && !view.display->turns.empty()))) return;
            if (std::chrono::steady_clock::now()>=deadline) throw std::runtime_error("archive host unavailable");
            std::this_thread::sleep_for(5ms);
        }
    };
    wait_ready(false);
    const Json command{{"type","dialogue.submit"},{"command","1"},{"submission","archive-one"},{"text","归档读回"},
        {"version","1"},{"request","send"}};
    const auto submitted = management::dispatch(&host,command,client);
    if (!submitted.at("receipt").contains("storedMessage")) throw std::runtime_error("expected durable command");
    wait_ready(true);
    const auto subscription = management::dispatch(&host,{{"type","messages.subscribe"},{"version","1"},{"request","join"}},client);
    const auto high = subscription.at("watermark");
    std::string failures;
    for (const std::string_view operation : {"page","poll","receipt","retry"}) {
        const bool paging = operation=="page";
        Json request = command;
        if (paging) {
            request={{"type","messages.read"},{"version","1"},{"request","page"},{"conversation",subscription.at("conversation")},
                {"direction","history"},{"cursor","0"},{"through",high},{"limit",1}};
        } else if (operation!="retry") {
            request={{"type","dialogue.read"},{"version","1"},{"request","poll"},
                {"command",operation=="receipt" ? "1" : ""},{"revision","unchanged"}};
        }
        Json reply;
        ReadProbe probe;
        std::exception_ptr read_error;
        std::jthread reader([&] {
            active_probe = &probe;
            try { reply = management::dispatch(&host,request,client); } catch (...) { read_error = std::current_exception(); }
            active_probe = nullptr;
        });
        if (!probe.entered.try_acquire_for(5s)) {
            probe.resume.release();
            throw std::runtime_error("archive SQL did not start");
        }
        std::binary_semaphore observed{0};
        std::jthread window([&] { (void)host.snapshot(); observed.release(); });
        const bool independent = observed.try_acquire_for(2s);
        probe.resume.release();
        reader.join();
        window.join();
        if (read_error) std::rethrow_exception(read_error);
        if (!independent || (paging && probe.statements>2))
            failures += std::string(operation)+" independent="+std::to_string(independent)+
                " statements="+std::to_string(probe.statements)+" ";
        if ((paging && (reply.at("records").size()!=1 || reply.at("watermark")!=high)) ||
            (!paging && operation!="retry" && reply.at("messageWatermark")!=high))
            throw std::runtime_error("incorrect archive receipt");
        if ((operation=="receipt" || operation=="retry") && reply.at("receipt").at("storedMessage")!=submitted.at("receipt").at("storedMessage"))
            throw std::runtime_error("wrong durable command");
    }
    if (!failures.empty()) throw std::runtime_error(failures);
}
