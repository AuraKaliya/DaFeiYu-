#include "host.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>
namespace dfy::app {
// 以测试适配器启动固定角色，实际状态输出到该局目录并在结束后回收同一个实例。
// 步骤：安装原插件 → 连接当前场景 → 推进直到停服 → 等待所有能力退出。
void run_scenario_host(ScenarioHost& host, const std::filesystem::path& package, const std::filesystem::path& root) {
    host.plugins().install(package);
    if (host.plugins().load("mc.companion")) throw std::runtime_error("scenario: could not load MC plugin");
    const auto id = host.open_companion("mc.companion");
    host.listen_companion(id);
    bool listening = false;
    std::string last;
    auto next = std::chrono::steady_clock::now();
    while (!host.companion_status()->closed) {
        host.advance_plugins();
        if (!listening && host.companion_inbox(id)->ready) {
            listening = true;
            std::cout << "DFY_LISTENING" << std::endl;
        }
        if (std::chrono::steady_clock::now() >= next) {
            if (std::filesystem::exists(root / "stop")) host.stop_companion(id);
            std::ostringstream board;
            scenario_command(host, "/companion status", board, std::cerr);
            scenario_command(host, "/companion board " + std::to_string(id), board, std::cerr);
            if (board.str() != last) {
                last = board.str();
                std::ofstream(root / "board.txt", std::ios::binary) << last;
            }
            next = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    host.conversation().close();
    while (host.close_plugins() == plugins::ShutdownResult::pending) host.advance_plugins();
    if (host.close_plugins() != plugins::ShutdownResult::closed) throw std::runtime_error("scenario: plugin did not exit");
}
}
