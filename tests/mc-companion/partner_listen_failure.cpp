#include "application.hpp"
#include "../fixtures/tools_v2/partner_fault_mode.h"
#include <dafeiyu/companion_abi_v2.h>
#include <dafeiyu/dynamic_library.hpp>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace dfy;
// 从同一活动 DLL 借用伙伴接口，读取真正的插件阶段。
uint32_t partner_phase(const std::shared_ptr<plugins::PluginInstance>& plugin) {
    const auto api=plugin->query<dfy_v2_companion_partner_api>(DFY_V2_COMPANION_PARTNER_INTERFACE,DFY_V2_COMPANION_PARTNER_VERSION);
    if (!api) throw std::runtime_error("fixture did not provide the partner role");
    dfy_v2_partner_status status{};
    plugin->invoke(*api,[&](const auto& table,auto* raw) {
        if (table.status(raw,&status,nullptr)!=DFY_V2_OK) throw std::runtime_error("cannot read original partner status");
    });
    return status.phase;
}

// 区分启动失败、停止接纳和实际退出，在插件仍退出中的每一次操作都保留原会话责任。
// 步骤：从正式入口触发绑定失败 → 核对停止阶段及切换 → 开放退出闸门 → 核实宿主关闭与卸载。
void verify(const std::filesystem::path& package,const std::filesystem::path& data,bool refused_stop) {
    app::Application host({},data/"packages",data/"user",model::Backend{[](const auto&,const auto&)->model::Response {
        throw std::runtime_error("lifecycle verification must not request a model");
    }});
    const auto manifest=host.plugins().install(package);
    platform::DynamicLibrary controls(manifest.entry);
    const auto mode=reinterpret_cast<void (DFY_V2_CALL*)(uint32_t)>(controls.symbol("dfy_tool_test_mode"));
    mode(refused_stop ? DFY_TEST_PARTNER_REJECT_FIRST_STOP : DFY_TEST_PARTNER_MISSING_MAILBOX);
    if (host.plugins().load(manifest.id)) throw std::runtime_error("could not load partner fixture");
    const auto plugin=host.plugins().instance(manifest.id);
    const auto session=host.open_companion(manifest.id);
    if (partner_phase(plugin)!=DFY_V2_PARTNER_CLOSED) throw std::runtime_error("unexpected initial phase");

    bool rejected=false;
    try {host.listen_companion(session,app::CompanionMode::partner);}
    catch(const std::exception&) {rejected=true;}
    const auto actual=partner_phase(plugin);
    const bool accepting=host.companion_inbox(session)->enabled;
    bool blocked=false;
    try {host.listen_companion(session,app::CompanionMode::scenario);}
    catch(const std::exception&) {blocked=true;}
    host.stop_companion(session);
    host.advance();
    const auto pending=partner_phase(plugin);
    const auto suspended=host.companion_status();

    mode(DFY_TEST_PARTNER_ALLOW_EXIT);
    for (unsigned i=0;i<4 && !host.companion_status()->closed;++i) host.advance();
    const auto ended=partner_phase(plugin);
    const auto unloaded=host.plugins().unload(manifest.id);
    const auto initial=refused_stop ? DFY_V2_PARTNER_LISTENING : DFY_V2_PARTNER_STOPPING;
    if (!rejected || accepting || actual!=initial)
        throw std::runtime_error("failed partner listen lost the original stop result");
    if (!blocked || pending!=DFY_V2_PARTNER_STOPPING || !suspended || suspended->closed)
        throw std::runtime_error("pending partner cleanup admitted another mode or reported a premature exit");
    if (ended!=DFY_V2_PARTNER_CLOSED || !host.companion_status()->closed || unloaded!=plugins::ShutdownResult::closed)
        throw std::runtime_error("original partner was not released after its verified exit");
}
}
// 为每次运行建立独立数据目录，以固定测试角色重现缺信箱的违约。
int wmain(int argc,wchar_t** argv) try {
    if (argc!=3) return 2;
    const auto root=std::filesystem::path(argv[2])/std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    verify(argv[1],root/"accepted-stop",false);
    verify(argv[1],root/"retried-stop",true);
    return 0;
} catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
