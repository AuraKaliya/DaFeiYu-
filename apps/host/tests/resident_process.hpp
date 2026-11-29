#pragma once
#include "management/resident.hpp"
#include <windows.h>
#include <chrono>
#include <stdexcept>

namespace dfy::test {
// 正常路径显式等待原进程结束，例外路径只清理本用例创建的子进程。
class ResidentProcess {
    struct Child {
        PROCESS_INFORMATION process{};
        // 即使构造中途失败也归还已创建的本体进程及句柄。
        ~Child() {
            if (process.hThread) CloseHandle(process.hThread);
            if (!process.hProcess) return;
            if (WaitForSingleObject(process.hProcess,0)==WAIT_TIMEOUT) {
                TerminateProcess(process.hProcess,2);
                WaitForSingleObject(process.hProcess,5000);
            }
            CloseHandle(process.hProcess);
        }
    } child_;
    std::filesystem::path profile_;
    std::string instance_;
  public:
    // 从正式参数入口隐藏启动本体，以真实管道回包核验就绪进程。
    // 步骤：传入隔离配置与档案目录 → 创建子进程 → 核对管道报告的 PID 和实例号。
    ResidentProcess(const std::filesystem::path& binary,const std::filesystem::path& config,
        const std::filesystem::path& packages,const std::filesystem::path& profile) : profile_(profile) {
        auto args=L"\""+binary.wstring()+L"\" --host \""+config.wstring()+L"\" --plugins \""+packages.wstring()+L"\" --data \""+profile.wstring()+L"\"";
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        if (!CreateProcessW(binary.c_str(),args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child_.process))
            throw std::runtime_error("could not launch the formal resident");
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(25);
        for (;;) {
            try {
                const auto state=management::resident_request(profile,{{"op","status"}});
                if (state.at("pid")==pid() && state.at("state")=="running") {
                    instance_=state.at("instance");
                    return;
                }
            } catch (const std::system_error&) {}
            if (std::chrono::steady_clock::now()>=deadline || WaitForSingleObject(child_.process.hProcess,20)!=WAIT_TIMEOUT)
                throw std::runtime_error("formal resident did not become ready");
        }
    }
    // 本用例持有进程句柄，禁止复制所有权。
    ResidentProcess(const ResidentProcess&)=delete;
    // 禁止覆盖仍需显式停止的子进程。
    ResidentProcess& operator=(const ResidentProcess&)=delete;
    // 返回原进程号以供独立客户端核对。
    DWORD pid() const noexcept { return child_.process.dwProcessId; }
    // 只向原实例请求退出并核实系统返回的实际退出码。
    void stop(const std::string& client={}) {
        (void)management::request_stop(profile_,instance_,client,nullptr);
        DWORD code=1;
        if (WaitForSingleObject(child_.process.hProcess,10000)!=WAIT_OBJECT_0 || !GetExitCodeProcess(child_.process.hProcess,&code) || code!=0)
            throw std::runtime_error("original resident did not exit normally");
    }
};
}
