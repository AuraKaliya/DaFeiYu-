#include "software_log.hpp"
#include "log_messages.hpp"
#include "software_log_files.hpp"
#include <windows.h>
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>
#include <string_view>
#include <system_error>
#include <thread>

namespace dfy::app {
namespace {
using namespace std::chrono;
constexpr std::array roles{"host","window","terminal"};
constexpr std::array events{"process.started","process.exiting","host.listening","host.launch","client.connected",
    "client.disconnected","stop.submitted","stop.accepted","stop.reply","profile.claim","configuration.read",
    "window.closing","webview.released","profile.cleaned","window.destroyed","conversation.drain","plugins.drain",
    "plugin.load","plugin.stop","plugin.unloaded","plugin.catalog","host.exited","tray.start",
    "poll.dialogue","poll.room","poll.run","poll.stop","tray.restored","tray.removed","poll.messages","messages.storage",
    "tray.open_panel","tray.open_logs","tray.confirm_exit"};
constexpr std::array results{"started","ok","failed","accepted","busy","pending","recovered","ended"};
constexpr std::size_t queue_limit = 128;

struct Entry {
    nlohmann::json fields;
    std::int64_t utc_ms, elapsed_ns;
    std::uint64_t sequence, lost;
};

// 核对随机身份的十进制分组格式，使自由文本无法经诊断字段写盘。
bool numeric_groups(std::string_view value, unsigned count) {
    for (unsigned index=0; index<count; ++index) {
        const auto end = value.find('-');
        const auto part = value.substr(0,end);
        if (part.empty() || part.size()>10 || part.find_first_not_of("0123456789")!=part.npos) return false;
        if (end==value.npos) return index+1==count;
        value.remove_prefix(end+1);
    }
    return false;
}

// 仅复制当前事件可关联的结构化身份和数值，停止操作在同一后台实例内唯一。
// 步骤：核对本体与窗口身份 → 从原实例派生退出操作号 → 保存已有数值。
nlohmann::json diagnostic_fields(const SoftwareFields& fields) {
    auto row = nlohmann::json::object();
    if (numeric_groups(fields.instance,3)) {
        row["instance"] = fields.instance;
        if (fields.shutdown) row["operation"] = "stop-"+std::string(fields.instance);
    }
    if (fields.client.starts_with("client-") && numeric_groups(fields.client.substr(7),4)) row["client"] = fields.client;
    if (fields.system_error) row["systemError"] = *fields.system_error;
    if (fields.exit_code) row["exitCode"] = *fields.exit_code;
    if (fields.duration_ms) row["durationMs"] = *fields.duration_ms;
    if (fields.count) row["count"] = *fields.count;
    if (fields.session) row["session"] = fields.session;
    if (fields.turn) row["turn"] = fields.turn;
    if (fields.plugin_instance) row["pluginInstance"] = fields.plugin_instance;
    if (fields.plugin_code) row["pluginCode"] = *fields.plugin_code;
    if (fields.step) row["step"]=fields.step;
    if (fields.attempt) row["attempt"]=fields.attempt;
    if (fields.invocation) row["invocation"]=fields.invocation;
    if (!fields.work.empty()) row["work"]=fields.work;
    if (!fields.trigger_kind.empty()) row["trigger"]={{"kind",fields.trigger_kind},{"event",fields.trigger_event},{"id",fields.trigger_id}};
    if (fields.peer_pid) row["peerPid"] = fields.peer_pid;
    constexpr std::array failures{"transport","protocol","management"};
    if (fields.poll_failure) row["failureKind"] = failures.at(static_cast<std::size_t>(*fields.poll_failure));
    if (fields.first_utc_ms) row["firstUtcMs"] = *fields.first_utc_ms;
    if (fields.last_utc_ms) row["lastUtcMs"] = *fields.last_utc_ms;
    return row;
}
}

struct SoftwareLog::State {
    const steady_clock::time_point origin = steady_clock::now();
    std::atomic<DWORD> fault{0};
    std::atomic_bool recorded{false};
    std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<Entry> pending;
    LogMessages messages;
    std::uint64_t startup = 0;
    std::string instance, client;
    bool shutting_down = false;
    std::uint64_t sequence = 0, lost = 0;
    std::jthread worker;

    // 保留首次错误并向进程诊断输出报告一次，业务入口继续按原结果收尾。
    void fail(DWORD code) noexcept {
        DWORD clear = 0;
        if (fault.compare_exchange_strong(clear,code)) std::fprintf(stderr,"Software log unavailable (error %lu).\n",code);
    }

    // 在持锁期间统一绑定采样时间、顺序和缺口，给正常退出保留最后一个槽位。
    bool enqueue(nlohmann::json fields, bool exiting = false) {
        if (pending.size() >= (exiting ? queue_limit : queue_limit-1)) { ++lost; return false; }
        pending.push_back({std::move(fields),duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(),
            duration_cast<nanoseconds>(steady_clock::now()-origin).count(),sequence+1,lost});
        ++sequence;
        lost = 0;
        ready.notify_one();
        return true;
    }

    // 在专用线程独占新的日志文件，逐条写入并在退出前排空队列。
    // 步骤：创建进程专属文件 → 等待事件或停止 → 编码允许字段并写出。
    void write(std::stop_token stop, const std::filesystem::path& profile, SoftwareRole role) {
        SoftwareLogFiles files(profile/"logs");
        const auto pid = GetCurrentProcessId();

        for (;;) {
            std::unique_lock lock(mutex);
            ready.wait(lock,stop,[this] { return !pending.empty(); });
            if (pending.empty()) break;
            auto entry = std::move(pending.front());
            pending.pop_front();
            lock.unlock();

            nlohmann::json row{{"schema",1},{"utcMs",entry.utc_ms},{"elapsedNs",entry.elapsed_ns},{"seq",entry.sequence},
                {"component",roles.at(static_cast<std::size_t>(role))},{"pid",pid}};
            row.update(entry.fields);
            if (entry.lost) row["droppedBefore"] = entry.lost;
            files.append(row.dump()+"\n");
            recorded = true;
        }
        files.close();
    }
};

// 生成与管理握手相同的三段随机身份，每次宿主启动独立签发。
std::string new_host_instance() {
    std::random_device random;
    return std::to_string(random())+"-"+std::to_string(random())+"-"+std::to_string(random());
}
// 在锁内取得这个时刻绑定的宿主实例，供文件头与控制端共用。
std::string SoftwareLog::instance() const {
    if (!state_) return {};
    std::lock_guard lock(state_->mutex);
    return state_->instance;
}

// 在日志线程创建文件，初始化失败仍允许产品按原入口运行。
// 步骤：分配进程内状态 → 启动独立写入 → 接纳启动记录。
SoftwareLog::SoftwareLog(const std::filesystem::path& profile, SoftwareRole role) noexcept {
    try {
        state_ = std::make_unique<State>();
        if (role==SoftwareRole::host) state_->instance=new_host_instance();
        state_->startup = define("software",{{"event","process.started"},{"version",1},{"level","info"},
            {"meaning","进程已启动"},{"fields",{{"build","text"}}}});
        auto* state = state_.get();
        state->worker = std::jthread([state,profile,role](std::stop_token stop) {
            try { state->write(stop,profile,role); }
            catch (const std::system_error& error) { state->fail(error.code().value()); }
            catch (...) { state->fail(ERROR_GEN_FAILURE); }
        });
        record(SoftwareEvent::process_started,SoftwareResult::started);
    } catch (...) {
        if (state_) state_->fail(ERROR_NOT_ENOUGH_MEMORY);
        else std::fputs("Software log unavailable (out of memory).\n",stderr);
    }
}

// jthread 先通知停止并等待已有记录实际写完，再释放队列和同步对象。
SoftwareLog::~SoftwareLog() = default;

// 在身份已经得到握手或宿主创建确认后更新默认关联，旧队列中的记录保持原值。
void SoftwareLog::bind(std::string_view instance, std::string_view client) noexcept {
    if (error() || !numeric_groups(instance,3) || (!client.empty() &&
        !(client.starts_with("client-") && numeric_groups(client.substr(7),4)))) return;
    try {
        std::lock_guard lock(state_->mutex);
        if (instance!=state_->instance) state_->shutting_down = false;
        state_->instance = instance;
        state_->client = client;
    } catch (...) { state_->fail(ERROR_NOT_ENOUGH_MEMORY); }
}

// 以进程内顺序签收有界记录，保留退出槽位和已丢失事件的数量。
// 步骤：核对写入状态与容量 → 在同一锁内采时和编号 → 唤醒写入线程。
void SoftwareLog::record(SoftwareEvent event, SoftwareResult result, SoftwareFields fields) noexcept {
    if (error()) return;
    try {
        std::lock_guard lock(state_->mutex);
        if (fields.instance.empty()) fields.instance = state_->instance;
        if (fields.client.empty() && fields.instance==state_->instance) fields.client = state_->client;
        if (!state_->instance.empty() && fields.instance==state_->instance) {
            if (fields.shutdown && ((result==SoftwareResult::accepted && (event==SoftwareEvent::stop_accepted || event==SoftwareEvent::stop_reply)) ||
                event==SoftwareEvent::host_exited))
                state_->shutting_down = true;
            fields.shutdown |= state_->shutting_down;
        }
        auto row = diagnostic_fields(fields);
        row["event"] = events.at(static_cast<std::size_t>(event));
        row["result"] = results.at(static_cast<std::size_t>(result));
        row["level"] = result==SoftwareResult::failed ? "error" : "info";
        if (event==SoftwareEvent::process_started) {
            row.update(state_->messages.message(state_->startup,{{"build",DFY_APPLICATION_BUILD}}));
            row["build"] = DFY_APPLICATION_BUILD;
            if (std::string_view(DFY_APPLICATION_COMMIT).size()) row["commit"] = DFY_APPLICATION_COMMIT;
        }
        state_->enqueue(std::move(row),event==SoftwareEvent::process_exiting);
    } catch (...) { state_->fail(ERROR_NOT_ENOUGH_MEMORY); }
}

// 登记时复制定义，冲突或错误保留给调用方，写入线程继续服务。
std::uint64_t SoftwareLog::define(std::string type, const nlohmann::json& definition) {
    if (error()) throw std::runtime_error("log: writer unavailable");
    std::lock_guard lock(state_->mutex);
    return state_->messages.define(std::move(type),definition);
}

// 校验后加入当前进程的同一有界队列，返回本次接纳状态。
bool SoftwareLog::submit(std::uint64_t handle, const nlohmann::json& content, SoftwareFields context) {
    if (error()) return false;
    std::lock_guard lock(state_->mutex);
    auto row = state_->messages.message(handle,content);
    if (context.instance.empty()) context.instance = state_->instance;
    row.update(diagnostic_fields(context));
    return state_->enqueue(std::move(row));
}

// 在进程返回前登记预期退出码，调用方沿用原来的结果。
int SoftwareLog::exiting(int code) noexcept {
    record(SoftwareEvent::process_exiting,code ? SoftwareResult::failed : SoftwareResult::ok,{.exit_code=code});
    return code;
}

// 不接触文件系统即可取得当前日志错误状态。
unsigned long SoftwareLog::error() const noexcept { return state_ ? state_->fault.load() : ERROR_NOT_ENOUGH_MEMORY; }

// 只按写入线程已经刷新的实效报告日志可用。
bool SoftwareLog::recorded() const noexcept { return state_ && state_->recorded.load(); }
}
