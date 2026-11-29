#include "plugin_logging.hpp"
#include "software_log.hpp"
#include <dafeiyu/plugin_manager.hpp>
#include <dafeiyu/plugin_tools.hpp>
#include <dafeiyu/tool_executor.hpp>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <thread>

// 通过正式插件工具执行固定委托，由命名管道替身独立保存原工作号。
// 步骤：安装插件并挂载软件日志 → 提交和取消原生工具 → 等待实际退出并卸载。
int wmain(int argc, wchar_t** argv) {
    using namespace dfy;
    try {
        if (argc!=3) throw std::runtime_error("package and root required");
        const std::filesystem::path root=argv[2];
        auto log=std::make_shared<app::SoftwareLog>(root/"user",app::SoftwareRole::host);
        auto events=std::make_shared<events::BroadcastChannel>(std::make_shared<events::EventStore>(16,64),4,8);
        plugins::PluginManager manager(root/"packages",root/"user",events);
        manager.enable_log(app::plugin_logging(log));
        manager.install(argv[1]);
        if (manager.load("mc.companion")) throw std::runtime_error("MC load");
        auto catalog=std::make_shared<agent::ToolCatalog>();
        plugins::PluginTools registration(manager.instance("mc.companion"),catalog);
        std::ifstream input(root/"orders.json");
        const auto orders=nlohmann::json::parse(input);
        for (const auto& order : orders) {
            const auto name=order.at("skill").get<std::string>();
            const std::array<std::string,1> ids{"mc.companion/"+name};
            const auto scope=catalog->snapshot(ids,true);
            const agent::RunId run{runtime::next_domain(),1};
            agent::ToolExecutor executor(run,scope);
            const auto receipt=executor.submit({{run,1},1},{"fixed",scope.definitions().at(0).name,order.at("args").dump()});
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(6);
            while (receipt->exit()->state()==runtime::OperationState::pending) {
                if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("action timeout: "+name);
                executor.advance();
                if (std::filesystem::exists(root/"cancel")) executor.close();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            std::filesystem::remove(root/"cancel");
        }
        registration.revoke();
        if (manager.unload("mc.companion")!=plugins::ShutdownResult::closed || !manager.close()) throw std::runtime_error("unload");
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
