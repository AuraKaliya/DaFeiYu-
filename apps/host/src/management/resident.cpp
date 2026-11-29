#include "resident.hpp"
#include "local_pipe.hpp"
#include "protocol.hpp"
#include "message_store.hpp"
#include "paths.hpp"
#include "tone_memory.hpp"
#include <nlohmann/json.hpp>
#include <random>
#include <array>
#include <utility>
#include <windows.h>

namespace dfy::management {
namespace {
using Json = nlohmann::json;
using app::SoftwareEvent;
using app::SoftwareResult;

// 由显式安装的档案资料和程序旁的 CPU 运行时启用语义补漏。
app::ToneRecallOptions profile_tone_encoder(const std::filesystem::path& profile,const std::shared_ptr<app::MessageStore>& store) {
    try {
        const auto assets=profile/"tone-embedding";
        if (!std::filesystem::exists(assets)) return {};
        const auto dll=app::executable_directory()/"onnxruntime.dll";
        if (std::filesystem::is_regular_file(dll))
            return app::prepare_tone_encoder(store,[assets,dll]{return model::open_bge_small_zh(assets,dll);},
                0.80,std::chrono::milliseconds(40));
    } catch (const std::exception&) {}
    return {.encoder_state=[] {return "unavailable";}};
}

// 在相同的用户管道内区分管理命令与业务消息，失效的客户端须重新建立观察身份。
// 步骤：核对版本与操作 → 处理连接、查询或退出 → 将有效客户端的业务请求交给统一协议。
Json handle(Host& host, const std::string& identity, const std::string& instance, StopSignal& intent, std::atomic_bool& stopping, const Json& request, app::SoftwareLog* log) {
    if (!request.is_object() || request.at("v")!=1) throw std::invalid_argument("invalid protocol");
    const auto& op = request.at("op").get_ref<const std::string&>();
    if (op=="status" && (request.size()==2 || (request.size()==3 && request.contains("instance")))) {
        if (request.contains("instance") && request.at("instance")!=instance) throw std::invalid_argument("host instance differs");
        Json status{{"state",stopping ? "stopping" : host.dialogue().display ? "running" : "starting"},
            {"instance",instance},{"pid",GetCurrentProcessId()},{"definition",identity}};
        if (stopping) {
            constexpr std::array phases{"requested","conversation","plugins","complete","failed"};
            const auto progress = host.stop_progress();
            const auto elapsed = progress.phase==StopPhase::requested ? 0 : std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-progress.since).count();
            status["progress"] = {{"stage",phases.at(static_cast<std::size_t>(progress.phase))},{"elapsedMs",elapsed},
                {"session",std::to_string(progress.run.session)},{"turn",std::to_string(progress.run.sequence)}};
            status["operation"] = "stop-"+instance;
        }
        return status;
    }
    if (op=="stop" && request.size()==3) {
        if (request.at("instance")!=instance) throw std::invalid_argument("host instance differs");
        if (intent.accept()) {
            stopping = true;
            if (log) log->record(SoftwareEvent::stop_accepted,SoftwareResult::accepted,{.instance=instance,.shutdown=true});
            host.close(true);
        }
        return {{"state","stopping"},{"instance",instance},{"operation","stop-"+instance}};
    }
    if (stopping) throw std::runtime_error("host is stopping");
    if (op=="connect" && request.size()==3) {
        if (request.at("definition")!=identity) throw std::invalid_argument("host configuration differs");
        const auto client = host.open_client();
        if (log) log->record(SoftwareEvent::client_connected,SoftwareResult::ok,{.instance=instance,.client=client});
        return {{"client",client},{"instance",instance},{"pid",GetCurrentProcessId()},{"stopWatch",true},{"readLanes",1}};
    }

    const auto& client = request.at("client").get_ref<const std::string&>();
    if (!host.visit_client(client)) throw std::invalid_argument("client expired");
    if (op=="disconnect" && request.size()==3) {
        host.close_client(client);
        if (log) log->record(SoftwareEvent::client_disconnected,SoftwareResult::ok,{.instance=instance,.client=client});
        return {{"state","disconnected"}};
    }
    if (op=="request" && request.size()==4) return dispatch(&host,request.at("body"),client);
    if (op=="terminal" && request.size()==4) return host.terminal().exchange(client,request.at("body"));
    throw std::invalid_argument("unknown operation");
}
}

// 先取得端点再创建应用，退出期间继续回答状态查询并等待工作实际结束。
// 步骤：取得目录和端点 → 启动本体 → 首次就绪后挂接可选托盘并服务请求 → 业务退出后释放托盘。
int serve_resident(const std::filesystem::path& profile, const std::string& identity, Host::Open open,
    std::stop_token stop, app::SoftwareLog* log, StartResidentTray start_tray) {
    ProfileLease lease(profile,log);
    LocalPipe pipe(profile), pages(profile,PipeLane::archive), snapshots(profile,PipeLane::published);
    auto instance = log ? log->instance() : std::string{};
    if (instance.empty()) instance = app::new_host_instance();
    StopSignal intent(instance);
    if (log) {
        log->bind(instance);
        log->record(SoftwareEvent::host_listening,SoftwareResult::ok);
    }
    // 即使管道异常离开，逆序析构也先等待业务线程，再释放托盘与目录所有权。
    std::unique_ptr<ResidentTray> tray;
    std::shared_ptr<app::MessageStore> messages;
    try { messages = std::make_shared<app::MessageStore>(profile,log); }
    catch (...) {
        if (log) log->record(SoftwareEvent::message_storage,SoftwareResult::failed);
        throw;
    }
    auto tone_recall=profile_tone_encoder(profile,messages);
    Host host(std::move(open),{},log,std::move(messages),instance,std::move(tone_recall));
    std::atomic_bool stopping=false, reader_failed=false;
    // 只读端点校验自己的请求类型，原端点继续接纳旧客户协议和有顺序依赖的操作。
    const auto dispatch_on = [&](PipeLane lane,const std::string& input) {
        try {
            const auto request=Json::parse(input);
            if (lane!=PipeLane::ordered && (request.at("op")!="request" ||
                request_lane(request.at("body").at("type").get_ref<const std::string&>())!=lane))
                throw std::invalid_argument("management: request does not belong to read lane");
            return Json{{"v",1},{"result",handle(host,identity,instance,intent,stopping,request,log)}}.dump();
        } catch (const Json::exception&) { return Json{{"v",1},{"error","invalid management message"}}.dump(); }
        catch (const std::invalid_argument& error) { return Json{{"v",1},{"error",error.what()}}.dump(); }
        catch (const std::runtime_error&) { return Json{{"v",1},{"error","management operation unavailable"}}.dump(); }
    };
    // 每条只读通道仅保留一个在途交换；关闭时等待该原始查询和客户确认真正退出。
    const auto serve_reads = [&](std::stop_token leave,LocalPipe& endpoint,PipeLane lane) {
        try {
            while (!leave.stop_requested())
                endpoint.serve_one(std::chrono::milliseconds(50),[&](const auto& input){return dispatch_on(lane,input);});
        } catch (const std::exception&) { reader_failed=true; }
    };
    std::jthread history_worker(serve_reads,std::ref(pages),PipeLane::archive);
    std::jthread snapshot_worker(serve_reads,std::ref(snapshots),PipeLane::published);
    while (!host.exited()) {
        if ((stop.stop_requested() || reader_failed) && !stopping.exchange(true)) host.close();
        if (start_tray && !stopping && host.dialogue().display) {
            auto start = std::exchange(start_tray,nullptr);
            try { tray = start(profile,instance,log); }
            catch (const std::system_error& error) {
                if (log) log->record(SoftwareEvent::tray_start,SoftwareResult::failed,{.system_error=error.code().value()});
            } catch (...) {
                if (log) log->record(SoftwareEvent::tray_start,SoftwareResult::failed);
            }
        }
        pipe.serve_one(std::chrono::milliseconds(100),[&](const std::string& input){return dispatch_on(PipeLane::ordered,input);});
    }
    return host.failed() || reader_failed ? 1 : 0;
}

}
