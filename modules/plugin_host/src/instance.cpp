#include <dafeiyu/plugin_instance.hpp>
#include <dafeiyu/plugin_config.hpp>
#include <dafeiyu/activity_abi_v2.h>

namespace dfy::plugins {
PluginInstance::State* PluginInstance::retained_ = nullptr;
std::size_t PluginInstance::resident_ = 0;
struct PluginInstance::State {
    // 在任何实例副作用前完成全部宿主分配、能力校验及配置读取。
    // 步骤：签发实例代次并加载模块与服务 → 查询完整生命周期 → 配置事件、可选组及通知 → 登记宿主状态名额。
    State(const Manifest& manifest, std::shared_ptr<const EffectiveConfig> settings,
        std::shared_ptr<events::BroadcastChannel> channel, InstanceLimits limits, std::shared_ptr<events::ConsumerGroup> group)
        : generation(runtime::next_domain()), module(manifest, limits.code_leases, limits.active_calls), host(limits.references, limits.readers),
          config(std::move(settings)), id(manifest.id), name(manifest.name), version(manifest.version) {
        lifecycle = module.query<dfy_v2_lifecycle_api>(DFY_V2_LIFECYCLE_INTERFACE, 1);
        if (!lifecycle) throw std::runtime_error("instance: lifecycle unavailable");
        {
            auto call = lifecycle->enter(); const auto& api = call.api();
            if (!api.create || !api.start || !api.request_stop || !api.poll_stop || !api.destroy) throw std::runtime_error("instance: incomplete lifecycle");
        }
        host.enable_events(std::move(channel), limits.requests);
        if (group) host.enable_group(std::move(group),limits.requests);
        host.enable_notifications(module.retain_code(), limits.notifications);
        ++resident_;
    }
    // 只在已安全回收后由控制器或保留表销毁，归还宿主状态名额。
    ~State() { --resident_; }
    // 在正确绑定和活动保护中调用状态入口，隔离错误正文及异常。
    template<class Action>
    uint32_t invoke(Action action) noexcept {
        try {
            auto binding = host.bind(); auto call = lifecycle->enter();
            dfy_v2_error diagnostic{};
            const auto status = action(call.api(), &diagnostic);
            if (diagnostic.length > DFY_V2_ERROR_CAPACITY || (!status && diagnostic.length)) return DFY_V2_FAILED;
            return status;
        } catch (...) { return DFY_V2_FAILED; }
    }
    // 保留每个已完成阶段，失败不销毁未知状态的实例或释放代码。
    // 步骤：拒绝活动及外部持有 → 关闭宿主入口 → 请求及查询停止 → 单次销毁 → 结束服务并释放模块。
    ShutdownResult shutdown() noexcept {
        try {
            if (phase == InstancePhase::unloaded) return ShutdownResult::closed;
            if (module.active_calls()) return ShutdownResult::busy;
            if (host.processing_busy() || host.agents_busy()) return ShutdownResult::busy;
            if (module.code_leases() > (lifecycle ? 1 : 0) + (activity ? 1 : 0) + host.code_holds()) return ShutdownResult::in_use;
            if (phase == InstancePhase::broken) return ShutdownResult::failed;
            if (!host.begin_shutdown()) { error = DFY_V2_FAILED; return ShutdownResult::failed; }
            if (phase != InstancePhase::destroyed) phase = InstancePhase::stopping;
            if (instance && !stop_requested) {
                const auto status = invoke([&](const auto& api, auto* e) { return api.request_stop(instance, e); });
                if (status) { error = status; return ShutdownResult::failed; }
                stop_requested = true;
            }
            if (instance && !stopped) {
                uint32_t result = 0;
                const auto status = invoke([&](const auto& api, auto* e) { return api.poll_stop(instance, &result, e); });
                if (status) { error = status; return ShutdownResult::failed; }
                if (result == DFY_V2_STOP_PENDING) return ShutdownResult::pending;
                if (result != DFY_V2_STOPPED) { error = DFY_V2_FAILED; return ShutdownResult::failed; }
                stopped = true;
            }
            if (instance) {
                // 在调用前固定不可重放边界，契约违约时保留代码但绝不再次 destroy。
                phase = InstancePhase::broken;
                auto binding = host.bind(); auto call = lifecycle->enter();
                call.api().destroy(instance);
                instance = nullptr;
                phase = InstancePhase::destroyed;
            }
            if (!host.finish_shutdown()) { error = DFY_V2_FAILED; return ShutdownResult::failed; }
            activity.reset();
            lifecycle.reset();
            const auto result = module.close();
            if (result != platform::ModuleClose::closed) return result == platform::ModuleClose::busy ? ShutdownResult::busy : ShutdownResult::in_use;
            phase = InstancePhase::unloaded;
            return ShutdownResult::closed;
        } catch (...) { error = DFY_V2_FAILED; return ShutdownResult::failed; }
    }
    const runtime::DomainId generation;
    PluginModuleV2 module;
    HostServices host;
    std::shared_ptr<const EffectiveConfig> config;
    std::optional<Capability<dfy_v2_lifecycle_api>> lifecycle;
    std::optional<Capability<dfy_v2_activity_api>> activity;
    std::vector<dfy_v2_hook_description> hook_registrations;
    std::vector<dfy_v2_text_hook_description> text_hook_registrations;
    std::vector<dfy_v2_hook_description> transition_registrations;
    std::weak_ptr<platform::CodeLease> hook_code;
    std::string id;
    std::string name;
    std::string version;
    dfy_v2_instance* instance = nullptr;
    InstancePhase phase = InstancePhase::loaded;
    uint32_t error = 0;
    bool create_attempted = false, start_attempted = false, stop_requested = false, stopped = false;
    State* next = nullptr;
};

// 先核对全局有界名额并读取配置，构造阶段不执行插件 create。
PluginInstance::PluginInstance(const Manifest& manifest, const std::filesystem::path& user_data_root,
    std::shared_ptr<events::BroadcastChannel> channel, InstanceLimits limits, std::shared_ptr<events::ConsumerGroup> group) {
    if (resident_ >= maximum_instances) throw std::length_error("instance: host state capacity exhausted");
    state_ = std::make_unique<State>(manifest, load_config(manifest, user_data_root), std::move(channel), limits, std::move(group));
}
// 未完成状态转入预留在对象内的链节点，不分配内存，也不丢失清理责任。
PluginInstance::~PluginInstance() {
    if (state_ && state_->shutdown() != ShutdownResult::closed) {
        state_->next = retained_;
        retained_ = state_.release();
    }
}
// 创建前把信箱权限固定到已签发的实例代次。
void PluginInstance::enable_mailboxes(std::shared_ptr<events::Mailboxes> network, runtime::DomainId app) {
    if (state_->create_attempted || state_->phase != InstancePhase::loaded)
        throw std::logic_error("instance: cannot attach new services after create");
    state_->host.enable_mailboxes(std::move(network),app,state_->generation);
}

// 把宿主签发的包标识及代次绑定到本实例的日志调用。
void PluginInstance::enable_log(PluginLogSink sink) {
    if (state_->create_attempted) throw std::logic_error("instance: log attached after creation");
    state_->host.enable_log(std::move(sink),state_->id,state_->generation);
}

// 只为实际传入的原实例配置子会话权限。
void PluginInstance::enable_agents(std::weak_ptr<PluginAgents> service, const std::shared_ptr<PluginInstance>& instance) {
    if (instance.get() != this || state_->create_attempted || state_->phase != InstancePhase::loaded)
        throw std::logic_error("instance: invalid agent service attachment");
    state_->host.enable_agents(std::move(service),instance,state_->generation);
}

// 读取当前实例持有的信箱地址。
dfy_v2_mailbox_pair PluginInstance::mailbox_addresses() const { return state_->host.mailbox_addresses(); }

// 接受一次创建，失败指针违反契约时保留模块，不调用未知实例地址。
// 步骤：核对阶段 → 在保护内创建 → 固定成功或故障状态 → 对正常失败推进宿主清理。
uint32_t PluginInstance::create() noexcept {
    if (state_->create_attempted || state_->phase != InstancePhase::loaded) return DFY_V2_BUSY;
    state_->create_attempted = true;
    dfy_v2_instance* result = nullptr;
    const auto status = state_->invoke([&](const auto& api, auto* error) {
        return api.create(HostServices::query, {state_->config->json.data(), state_->config->json.size()}, &result, error);
    });
    if (!status && result) { state_->instance = result; state_->phase = InstancePhase::created; return DFY_V2_OK; }
    state_->error = status ? status : DFY_V2_FAILED;
    if (result) state_->phase = InstancePhase::broken;
    else (void)state_->shutdown();
    return state_->error;
}
// 启动后验证可选 Hook 注册，失败时关闭宿主入口并等待正常收尾。
// 步骤：提交一次启动 → 枚举并验证能力 → 发布成功状态或关闭宿主入口。
uint32_t PluginInstance::start() noexcept {
    if (state_->phase != InstancePhase::created || state_->start_attempted) return DFY_V2_BUSY;
    state_->start_attempted = true;
    auto status = state_->invoke([&](const auto& api, auto* error) { return api.start(state_->instance, error); });
    if (!status) {
        state_->phase = InstancePhase::active;
        try {
            auto activity = state_->module.query<dfy_v2_activity_api>(DFY_V2_ACTIVITY_INTERFACE,DFY_V2_ACTIVITY_VERSION);
            if (activity && !activity->enter().api().step) throw std::invalid_argument("instance: incomplete activity interface");
            state_->hook_registrations = load_hooks();
            state_->text_hook_registrations = load_text_hooks();
            state_->transition_registrations = load_transition_hooks();
            state_->host.seal_event_routes();
            state_->activity = std::move(activity);
        }
        catch (...) { state_->phase = InstancePhase::created; status = DFY_V2_FAILED; }
    }
    if (status) { state_->error = status; try { (void)state_->host.begin_shutdown(); } catch (...) {} }
    return status;
}
// 为接纳记录补齐原实例身份，不延长实例寿命。
void PluginInstance::capture_events(EventCapture capture) {
    state_->host.capture_events([capture = std::move(capture), owner = generation(), id = std::string(plugin_id())](const auto& event) {
        auto record = event;
        record.owner = owner;
        record.plugin = id;
        capture(record);
    });
}

// 在实例和模块活动保护内解析一个事件，随后把值复制给应用。
// 步骤：准备发送者身份 → 进入受保护调用 → 绑定事件原实例。
std::optional<RoutedEvent> PluginInstance::take_routed_event() {
    if (phase() != InstancePhase::active) return {};
    auto sender = std::string(plugin_id());
    auto code = retain_code();
    auto active = code.enter();
    auto event = state_->host.take_routed_event();
    if (event) {
        event->owner = generation();
        event->plugin = std::move(sender);
    }
    return event;
}
// 只暴露活动实例的固定注册顺序。
std::span<const dfy_v2_hook_description> PluginInstance::hooks() const noexcept {
    return phase() == InstancePhase::active ? std::span<const dfy_v2_hook_description>{state_->hook_registrations}
        : std::span<const dfy_v2_hook_description>{};
}
// 只借用活动实例原有的字段注册顺序。
std::span<const dfy_v2_text_hook_description> PluginInstance::text_hooks() const noexcept {
    return phase() == InstancePhase::active ? std::span<const dfy_v2_text_hook_description>{state_->text_hook_registrations}
        : std::span<const dfy_v2_text_hook_description>{};
}
// 借用已启动实例的系统阶段登记表。
std::span<const dfy_v2_hook_description> PluginInstance::transition_hooks() const noexcept {
    return phase() == InstancePhase::active ? std::span<const dfy_v2_hook_description>{state_->transition_registrations}
        : std::span<const dfy_v2_hook_description>{};
}
// 仅活动实例可被调度进入插件外层循环。
bool PluginInstance::has_activity() const noexcept { return phase() == InstancePhase::active && state_->activity.has_value(); }

// 执行已协商的原生步骤，将超出契约的返回视为插件活动故障。
// 步骤：核对阶段 → 绑定宿主与代码寿命 → 执行一次并校验建议等待时间。
std::uint32_t PluginInstance::advance_activity() {
    if (!has_activity()) throw std::logic_error("instance: activity unavailable");
    auto binding = bind_active();
    auto call = state_->activity->enter();
    uint32_t wait = 0;
    dfy_v2_error error{};
    if (call.api().step(state_->instance,&wait,&error) || error.length || wait > DFY_V2_ACTIVITY_MAX_WAIT_MS)
        throw std::runtime_error("instance: activity step failed");
    return wait;
}
// 推进同一实例的关停记录，不制造第二个销毁流程。
ShutdownResult PluginInstance::shutdown() noexcept { return state_->shutdown(); }
// 返回当前阶段供宿主显示和验收。
InstancePhase PluginInstance::phase() const noexcept { return state_->phase; }
// 返回最近失败码，成功收尾不抹去历史故障。
uint32_t PluginInstance::last_error() const noexcept { return state_->error; }
// 返回固定实例代次，不因启动、停止或重新绑定而变化。
runtime::DomainId PluginInstance::generation() const noexcept { return state_->generation; }
// 返回实例关联的包 ID，运行代次仍由 generation 单独表示。
std::string_view PluginInstance::plugin_id() const noexcept { return state_->id; }
// 返回原实例的清单显示名，供管理视图标注已登记的来源。
std::string_view PluginInstance::plugin_name() const noexcept { return state_->name; }
// 读取实例创建时固定的原包版本，不查询磁盘上的后续替换文件。
std::string_view PluginInstance::plugin_version() const noexcept { return state_->version; }
// 只返回同一次配置合并时按声明提取的公开字段与来源。
const PublicSettings& PluginInstance::public_settings() const noexcept { return state_->config->public_settings; }
// 在原实例生命周期内提供冻结的包定义，后续重载另行读取。
const std::string& PluginInstance::status_definitions() const noexcept { return state_->config->status_definitions; }
// 返回本代次原包声明的只读能力，业务线程按每次授予的原注册复核。
const std::string& PluginInstance::status_read_with() const noexcept { return state_->config->status_read_with; }
// 仅在原生实例活动期间允许查询新能力。
PluginModuleV2& PluginInstance::active_module() {
    if (state_->phase != InstancePhase::active) throw std::logic_error("instance: active capability context required");
    return state_->module;
}
// 保证实例仍活动后进入宿主服务上下文，离开调用时自动恢复原绑定。
HostServices::Binding PluginInstance::bind_active() const {
    if (state_->phase != InstancePhase::active) throw std::logic_error("instance: active capability context required");
    return state_->host.bind();
}
// 借用当前实例指针，仅供受保护调用内部使用。
dfy_v2_instance* PluginInstance::native_instance() const noexcept { return state_->instance; }
// 为明确的外部代码依赖签发凭证。
platform::CodeLease PluginInstance::retain_code() { return state_->module.retain_code(); }
// 返回在途回合共享的 Hook 模块租约，空闲时按需重新获取。
std::shared_ptr<platform::CodeLease> PluginInstance::pin_hook_code() {
    if (auto pin = state_->hook_code.lock()) return pin;
    auto pin = std::make_shared<platform::CodeLease>(retain_code());
    state_->hook_code = pin;
    return pin;
}
// 由宿主显式推进读取和通知，执行器运行由外层控制。
runtime::ScheduleResult PluginInstance::advance(runtime::FifoExecutor& executor) {
    state_->host.advance();
    return state_->host.schedule_one(executor);
}
// 复用实例宿主责任，将就绪通知送入公平调度及控制预留通路。
runtime::ScheduleResult PluginInstance::advance(runtime::OwnerScheduler& scheduler, runtime::Handle owner, runtime::TaskPriority priority) {
    state_->host.advance();
    return state_->host.schedule_one(scheduler,owner,priority);
}
// 复制保留项的非敏感诊断，原状态和代码继续留在宿主。
std::vector<RetainedInstance> PluginInstance::retained() {
    std::vector<RetainedInstance> result;
    for (auto* item = retained_; item; item = item->next) result.push_back({item->id, item->phase, item->error});
    return result;
}
// 逐项重试未完成状态，仅删除已经完成的节点；保留表本身不在进程退出时强制卸载。
// 步骤：拒绝递归并固定本轮边界 → 推进或重新保留节点 → 返回剩余责任数量。
std::size_t PluginInstance::retry_retained() {
    static bool retrying = false;
    if (retrying) throw std::logic_error("instance: recursive retained retry");
    retrying = true;
    auto* pending = std::exchange(retained_, nullptr);
    while (pending) {
        auto* item = pending;
        pending = item->next;
        if (item->shutdown() == ShutdownResult::closed) delete item;
        else { item->next = retained_; retained_ = item; }
    }
    retrying = false;
    std::size_t remaining = 0;
    for (auto* item = retained_; item; item = item->next) ++remaining;
    return remaining;
}
}
