#include <dafeiyu/plugin_companion.hpp>
#include <dafeiyu/plugin_manager.hpp>
#include <dafeiyu/plugin_tools.hpp>
#include <dafeiyu/tool_abi_v2.h>
#include <algorithm>
#include <fstream>
#include <iostream>

namespace {
using namespace dfy;

struct Binding { std::string_view name, purpose; bool changes; };
constexpr Binding fixed[] = {
    {"inspect","visit.inspect",true}, {"ask","question.open",true}, {"admit","collect.admit",true},
    {"receipt","collect.receipt",false}, {"mine","collect.mine",true}, {"return","collect.return",true},
    {"survey","search.progress",false},
};

// 使目录、ABI 直接起动与模型范围中的任意泄漏都使验收失败。
void check(bool condition, const char* reason) { if (!condition) throw std::runtime_error(reason); }

// 在独立实例内核对有配对凭据时七种场景工具与正常玩家技能的实际可见性。
// 步骤：安装真实 DLL → 检查目录与角色范围 → 通过公开 ABI 尝试旧工具 → 撤销并卸载。
void verify(const std::filesystem::path& package, const std::filesystem::path& root, bool scenario) {
    const auto settings = root / "user" / "plugins" / "mc.companion";
    std::filesystem::create_directories(settings);
    std::ofstream(settings / "settings.json") << R"({"channel":"catalog-check","bridgeKey":")" << std::string(64,'a') << "\"}";
    const auto events = std::make_shared<events::BroadcastChannel>(std::make_shared<events::EventStore>(32,64),4,8);
    plugins::PluginManager manager(root / "packages", root / "user", events);
    manager.install(package);
    check(manager.load("mc.companion") == 0, "failed to load paired package");
    {
        const auto instance = manager.instance("mc.companion");
        const auto catalog = std::make_shared<agent::ToolCatalog>();
        plugins::PluginTools registration(instance, catalog);
        const auto ids = registration.ids();
        const auto skills = plugins::companion_skills(*instance,*catalog);
        const auto actual = catalog->snapshot(skills,true).descriptions();
        check(std::ranges::find(skills,"mc.companion/observe") != skills.end() && actual.size() == skills.size(), "normal model capability missing");
        auto tools = instance->query<dfy_v2_tool_api>(DFY_V2_TOOL_INTERFACE,DFY_V2_TOOL_VERSION);
        check(tools.has_value(), "tools ABI missing");
        for (const auto& tool : fixed) {
            const std::string id = std::string("mc.companion/") + std::string(tool.name);
            check((std::ranges::find(ids,id) != ids.end()) == scenario, "wrong tool catalog");
            check(plugins::companion_route(*instance,*catalog,tool.purpose,tool.changes).has_value() == scenario, "wrong role route");
            check(std::ranges::find(skills,id) == skills.end(), "fixed tool reached partner model scope");
            const auto result = instance->invoke(*tools,[&](const auto& api, auto* native) {
                dfy_v2_tool_ticket ticket{};
                dfy_v2_error error{};
                return api.begin(native, {tool.name.data(),tool.name.size()}, nullptr, &ticket, &error);
            });
            check(result == (scenario ? DFY_V2_ABI_MISMATCH : DFY_V2_NOT_FOUND), "wrong direct call boundary");
        }
    }
    check(manager.unload("mc.companion") == plugins::ShutdownResult::closed, "plugin remained active");
}
}

// 对发布包和相同 ABI 的固定测试包执行同一组正反例。
int wmain(int argc, wchar_t** argv) {
    try {
        check(argc == 4, "release package, scenario package and test directory required");
        const auto root = std::filesystem::path(argv[3]) / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        verify(argv[1],root / "release",false);
        verify(argv[2],root / "scenario",true);
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
