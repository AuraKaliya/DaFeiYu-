#pragma once
#include "host.hpp"
#include "resident_connection.hpp"
#include "software_log.hpp"
#include <nlohmann/json_fwd.hpp>

namespace dfy::management {
// 由常驻本体持有的托盘寿命，原生实现自行管理消息线程。
struct ResidentTray {
    // 在业务线程实际收尾后释放图标并等待托盘线程离开。
    virtual ~ResidentTray() = default;
};
// 首次就绪时启动托盘并立即返回；无桌面可返回空值。异步菜单须复制原目录和实例号。
using StartResidentTray = std::function<std::unique_ptr<ResidentTray>(const std::filesystem::path& profile,
    const std::string& instance, app::SoftwareLog* log)>;
// 独占目录端点并运行本体，客户端离开后继续推进，显式关闭后返回实际退出结果。
int serve_resident(const std::filesystem::path& profile, const std::string& identity, Host::Open open,
    std::stop_token stop = {}, app::SoftwareLog* log = nullptr, StartResidentTray start_tray = {});
}
